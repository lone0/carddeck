#define _GNU_SOURCE

#include "wifi_ctl.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <limits.h>
#include <linux/netlink.h>
#include <linux/rfkill.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static const char *net_sysfs_dir(void)
{
	const char *env = getenv("CARDDECK_NET_SYSFS");

	return (env && *env) ? env : "/sys/class/net";
}

static const char *rfkill_sysfs_dir(void)
{
	const char *env = getenv("CARDDECK_RFKILL_SYSFS");

	return (env && *env) ? env : "/sys/class/rfkill";
}

static const char *wpa_ctrl_dir(void)
{
	const char *env = getenv("CARDDECK_WPA_CTRL_DIR");

	return (env && *env) ? env : "/var/run/wpa_supplicant";
}

static bool read_small_file(const char *path, char *buf, size_t size)
{
	FILE *f = fopen(path, "r");
	size_t len;

	if (!f)
		return false;
	if (!fgets(buf, (int)size, f)) {
		fclose(f);
		return false;
	}
	fclose(f);
	len = strlen(buf);
	while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
		buf[--len] = '\0';
	return true;
}

static bool read_u64_file(const char *path, uint64_t *val)
{
	char buf[64];

	if (!read_small_file(path, buf, sizeof(buf)))
		return false;
	char *end = NULL;
	unsigned long long v = strtoull(buf, &end, 10);
	if (end == buf)
		return false;
	*val = (uint64_t)v;
	return true;
}

static bool is_wireless_iface(const char *iface)
{
	char path[PATH_MAX];
	struct stat st;

	if (snprintf(path, sizeof(path), "%s/%s/wireless",
			net_sysfs_dir(), iface) < (int)sizeof(path) &&
			stat(path, &st) == 0 && S_ISDIR(st.st_mode))
		return true;
	if (snprintf(path, sizeof(path), "%s/%s/phy80211",
			net_sysfs_dir(), iface) < (int)sizeof(path) &&
			stat(path, &st) == 0)
		return true;
	return false;
}

static void detect_interfaces(char *wifi_if, size_t wifi_sz,
		char *eth_if, size_t eth_sz)
{
	const char *forced = getenv("CARDDECK_WIFI_IFACE");
	bool eth_is_up = false;
	DIR *dir;

	wifi_if[0] = '\0';
	eth_if[0] = '\0';
	if (forced && *forced)
		snprintf(wifi_if, wifi_sz, "%s", forced);

	dir = opendir(net_sysfs_dir());
	if (!dir)
		return;
	struct dirent *ent;
	while ((ent = readdir(dir)) != NULL) {
		if (ent->d_name[0] == '.' || strcmp(ent->d_name, "lo") == 0)
			continue;
		if (is_wireless_iface(ent->d_name)) {
			if (!wifi_if[0])
				snprintf(wifi_if, wifi_sz, "%s", ent->d_name);
			continue;
		}
		/* Ignore non-Ethernet tunnel pseudo-interfaces (e.g. sit0, type != 1) */
		char path[PATH_MAX], buf[32] = "";
		if (snprintf(path, sizeof(path), "%s/%s/type",
				net_sysfs_dir(), ent->d_name) < (int)sizeof(path) &&
				read_small_file(path, buf, sizeof(buf)) && atoi(buf) != 1)
			continue;
		buf[0] = '\0';
		if (snprintf(path, sizeof(path), "%s/%s/operstate",
				net_sysfs_dir(), ent->d_name) < (int)sizeof(path))
			read_small_file(path, buf, sizeof(buf));
		bool up = (strcmp(buf, "up") == 0);
		if (!eth_if[0] || (up && !eth_is_up)) {
			snprintf(eth_if, eth_sz, "%s", ent->d_name);
			eth_is_up = up;
		}
	}
	closedir(dir);
}

static void check_wlan_rfkill(bool *soft, bool *hard)
{
	DIR *dir = opendir(rfkill_sysfs_dir());

	*soft = false;
	*hard = false;
	if (!dir)
		return;
	struct dirent *ent;
	while ((ent = readdir(dir)) != NULL) {
		if (strncmp(ent->d_name, "rfkill", 6) != 0)
			continue;
		char path[PATH_MAX], buf[32];
		if (snprintf(path, sizeof(path), "%s/%s/type",
				rfkill_sysfs_dir(), ent->d_name) >= (int)sizeof(path))
			continue;
		if (!read_small_file(path, buf, sizeof(buf)) || strcmp(buf, "wlan") != 0)
			continue;
		if (snprintf(path, sizeof(path), "%s/%s/soft",
				rfkill_sysfs_dir(), ent->d_name) < (int)sizeof(path) &&
				read_small_file(path, buf, sizeof(buf)) && atoi(buf) != 0)
			*soft = true;
		if (snprintf(path, sizeof(path), "%s/%s/hard",
				rfkill_sysfs_dir(), ent->d_name) < (int)sizeof(path) &&
				read_small_file(path, buf, sizeof(buf)) && atoi(buf) != 0)
			*hard = true;
	}
	closedir(dir);
}

static void populate_iface_ips(const char *iface, char *ipv4, size_t v4sz,
		char *ipv6, size_t v6sz)
{
	struct ifaddrs *ifap = NULL;
	char link_local[64] = "";

	ipv4[0] = '\0';
	ipv6[0] = '\0';
	if (!iface || !*iface || getifaddrs(&ifap) != 0)
		return;

	for (struct ifaddrs *ifa = ifap; ifa; ifa = ifa->ifa_next) {
		if (!ifa->ifa_name || !ifa->ifa_addr)
			continue;
		if (strcmp(ifa->ifa_name, iface) != 0)
			continue;
		if (ifa->ifa_addr->sa_family == AF_INET && !ipv4[0]) {
			const struct sockaddr_in *sin =
				(const struct sockaddr_in *)ifa->ifa_addr;
			inet_ntop(AF_INET, &sin->sin_addr, ipv4, (socklen_t)v4sz);
		} else if (ifa->ifa_addr->sa_family == AF_INET6) {
			const struct sockaddr_in6 *sin6 =
				(const struct sockaddr_in6 *)ifa->ifa_addr;
			char addr[64];
			if (inet_ntop(AF_INET6, &sin6->sin6_addr, addr, sizeof(addr))) {
				if (IN6_IS_ADDR_LINKLOCAL(&sin6->sin6_addr)) {
					if (!link_local[0])
						snprintf(link_local, sizeof(link_local), "%s", addr);
				} else if (!ipv6[0]) {
					snprintf(ipv6, v6sz, "%s", addr);
				}
			}
		}
	}
	if (!ipv6[0] && link_local[0])
		snprintf(ipv6, v6sz, "%s", link_local);
	freeifaddrs(ifap);
}

static void decode_wpa_ssid(const char *in, char *out, size_t out_size)
{
	size_t o = 0;

	for (size_t i = 0; in[i] && o + 1 < out_size; ) {
		if (in[i] == '\\' && in[i + 1] == 'x' &&
				isxdigit((unsigned char)in[i + 2]) &&
				isxdigit((unsigned char)in[i + 3])) {
			char hex[3] = {in[i + 2], in[i + 3], '\0'};
			unsigned long v = strtoul(hex, NULL, 16);
			if (v > 0)
				out[o++] = (char)v;
			i += 4;
		} else if (in[i] == '\\' && in[i + 1]) {
			out[o++] = in[i + 1];
			i += 2;
		} else {
			out[o++] = in[i++];
		}
	}
	out[o] = '\0';
}

static bool wpa_request(const char *iface, const char *cmd,
		char *reply, size_t reply_size)
{
	static unsigned int seq = 0;
	struct sockaddr_un local, dest;
	char local_path[PATH_MAX];
	char dest_path[PATH_MAX];
	const char *rt = getenv("XDG_RUNTIME_DIR");
	int fd;

	if (reply && reply_size > 0)
		reply[0] = '\0';
	if (!iface || !*iface || !cmd || !*cmd)
		return false;

	if (snprintf(dest_path, sizeof(dest_path), "%s/%s",
			wpa_ctrl_dir(), iface) >= (int)sizeof(dest_path))
		return false;
	if (strlen(dest_path) >= sizeof(dest.sun_path))
		return false;

	if (!rt || !*rt)
		rt = "/tmp";
	if (snprintf(local_path, sizeof(local_path), "%s/carddeck-wpa-%ld-%u.sock",
			rt, (long)getpid(), ++seq) >= (int)sizeof(local_path))
		return false;
	if (strlen(local_path) >= sizeof(local.sun_path))
		return false;

	fd = socket(AF_UNIX, SOCK_DGRAM, 0);
	if (fd < 0)
		return false;

	memset(&local, 0, sizeof(local));
	local.sun_family = AF_UNIX;
	memcpy(local.sun_path, local_path, strlen(local_path) + 1);
	unlink(local_path);
	if (bind(fd, (struct sockaddr *)&local, sizeof(local)) != 0) {
		close(fd);
		return false;
	}
	(void)chmod(local_path, 0600);

	memset(&dest, 0, sizeof(dest));
	dest.sun_family = AF_UNIX;
	memcpy(dest.sun_path, dest_path, strlen(dest_path) + 1);
	if (connect(fd, (struct sockaddr *)&dest, sizeof(dest)) != 0) {
		close(fd);
		unlink(local_path);
		return false;
	}

	ssize_t sent = send(fd, cmd, strlen(cmd), 0);
	if (sent < 0 || (size_t)sent != strlen(cmd)) {
		close(fd);
		unlink(local_path);
		return false;
	}

	struct pollfd pfd = {fd, POLLIN, 0};
	int pr = poll(&pfd, 1, 1000);
	bool ok = false;
	if (pr > 0 && (pfd.revents & POLLIN)) {
		if (reply && reply_size > 1) {
			ssize_t n = recv(fd, reply, reply_size - 1, 0);
			if (n >= 0) {
				reply[n] = '\0';
				ok = true;
			}
		} else {
			char discard[64];
			ok = recv(fd, discard, sizeof(discard), 0) >= 0;
		}
	}

	close(fd);
	unlink(local_path);
	return ok;
}

static void read_proc_wireless_signal(const char *iface,
		int *signal_dbm, bool *has_sig, int *noise_dbm, bool *has_noise)
{
	FILE *f = fopen("/proc/net/wireless", "r");
	char line[256];

	if (!f)
		return;
	while (fgets(line, sizeof(line), f)) {
		char *colon = strchr(line, ':');
		if (!colon)
			continue;
		*colon = '\0';
		char *name = line;
		while (*name && isspace((unsigned char)*name))
			name++;
		if (strcmp(name, iface) != 0)
			continue;
		unsigned int status = 0;
		double qual = 0, level = 0, noise = 0;
		if (sscanf(colon + 1, " %x %lf %lf %lf", &status, &qual, &level, &noise) >= 3) {
			int lvl = (int)level;
			if (lvl > 0)
				lvl -= 256;
			if (lvl < 0 && lvl >= -120) {
				*signal_dbm = lvl;
				*has_sig = true;
			}
			int ns = (int)noise;
			if (ns > 0 && ns <= 255)
				ns -= 256;
			if (ns < 0 && ns >= -120) {
				*noise_dbm = ns;
				*has_noise = true;
			}
		}
		break;
	}
	fclose(f);
}

void wifi_get_status(struct wifi_status *out)
{
	char reply[4096];

	memset(out, 0, sizeof(*out));
	detect_interfaces(out->iface, sizeof(out->iface),
		out->eth_iface, sizeof(out->eth_iface));
	if (out->eth_iface[0])
		populate_iface_ips(out->eth_iface, out->eth_ipv4, sizeof(out->eth_ipv4),
			out->eth_ipv6, sizeof(out->eth_ipv6));

	if (!out->iface[0])
		return;

	out->has_wifi = true;
	check_wlan_rfkill(&out->rfkill_soft, &out->rfkill_hard);
	populate_iface_ips(out->iface, out->ipv4, sizeof(out->ipv4),
		out->ipv6, sizeof(out->ipv6));

	if (wpa_request(out->iface, "STATUS", reply, sizeof(reply))) {
		out->wpa_reachable = true;
		char *p = reply;
		while (p && *p) {
			char *nl = strchr(p, '\n');
			if (nl)
				*nl = '\0';
			char *eq = strchr(p, '=');
			if (eq) {
				*eq = '\0';
				const char *k = p;
				const char *v = eq + 1;
				if (strcmp(k, "wpa_state") == 0)
					snprintf(out->state, sizeof(out->state), "%s", v);
				else if (strcmp(k, "ssid") == 0)
					decode_wpa_ssid(v, out->ssid, sizeof(out->ssid));
				else if (strcmp(k, "bssid") == 0)
					snprintf(out->bssid, sizeof(out->bssid), "%s", v);
				else if (strcmp(k, "freq") == 0)
					out->freq_mhz = atoi(v);
				else if (strcmp(k, "key_mgmt") == 0)
					snprintf(out->key_mgmt, sizeof(out->key_mgmt), "%s", v);
				else if (strcmp(k, "pairwise_cipher") == 0)
					snprintf(out->pairwise_cipher, sizeof(out->pairwise_cipher), "%s", v);
				else if (strcmp(k, "ip_address") == 0 && !out->ipv4[0])
					snprintf(out->ipv4, sizeof(out->ipv4), "%s", v);
				else if (strcmp(k, "ip6_address") == 0 && !out->ipv6[0])
					snprintf(out->ipv6, sizeof(out->ipv6), "%s", v);
			}
			p = nl ? nl + 1 : NULL;
		}
		out->connected = (strcmp(out->state, "COMPLETED") == 0);

		if (out->connected &&
				wpa_request(out->iface, "SIGNAL_POLL", reply, sizeof(reply))) {
			int beacon_rssi = 0;
			bool has_beacon_rssi = false;
			int pos_rssi = 0;
			bool has_pos_rssi = false;
			char *sp = reply;
			while (sp && *sp) {
				char *nl = strchr(sp, '\n');
				if (nl)
					*nl = '\0';
				int val = 0;
				if (sscanf(sp, "RSSI=%d", &val) == 1) {
					if (val < 0 && val > -130) {
						out->signal_dbm = val;
						out->has_signal = true;
					} else if (val >= 0 && val <= 40) {
						pos_rssi = val;
						has_pos_rssi = true;
					}
				} else if (sscanf(sp, "AVG_BEACON_RSSI=%d", &val) == 1 &&
						val < 0 && val > -130) {
					beacon_rssi = val;
					has_beacon_rssi = true;
				} else if (sscanf(sp, "NOISE=%d", &val) == 1 && val < 0 && val > -130) {
					out->noise_dbm = val;
					out->has_noise = true;
				} else if (sscanf(sp, "FREQUENCY=%d", &val) == 1 && val > 0 && !out->freq_mhz) {
					out->freq_mhz = val;
				}
				sp = nl ? nl + 1 : NULL;
			}
			if (!out->has_signal && has_beacon_rssi) {
				out->signal_dbm = beacon_rssi;
				out->has_signal = true;
			} else if (!out->has_signal && has_pos_rssi) {
				out->signal_dbm = pos_rssi;
				out->has_signal = true;
			}
		}
	}

	if (!out->has_signal)
		read_proc_wireless_signal(out->iface, &out->signal_dbm, &out->has_signal,
			&out->noise_dbm, &out->has_noise);
}

bool wifi_read_counters(const char *iface, struct wifi_net_counters *out)
{
	char path[PATH_MAX];
	bool ok = true;

	memset(out, 0, sizeof(*out));
	if (!iface || !*iface)
		return false;

#define READ_STAT(field, name) do { \
	if (snprintf(path, sizeof(path), "%s/%s/statistics/" name, \
			net_sysfs_dir(), iface) >= (int)sizeof(path) || \
			!read_u64_file(path, &out->field)) \
		ok = false; \
} while (0)

	READ_STAT(rx_bytes, "rx_bytes");
	READ_STAT(tx_bytes, "tx_bytes");
	READ_STAT(rx_packets, "rx_packets");
	READ_STAT(tx_packets, "tx_packets");
	READ_STAT(rx_errors, "rx_errors");
	READ_STAT(tx_errors, "tx_errors");
	READ_STAT(rx_dropped, "rx_dropped");
	READ_STAT(tx_dropped, "tx_dropped");
#undef READ_STAT

	out->valid = ok;
	return ok;
}

bool wifi_trigger_scan(const char *iface)
{
	char reply[64];

	return wpa_request(iface, "SCAN", reply, sizeof(reply)) &&
		(strncmp(reply, "OK", 2) == 0 || strstr(reply, "FAIL-BUSY") != NULL);
}

size_t wifi_get_saved_networks(const char *iface,
		struct wifi_saved_net *out, size_t max_out)
{
	char reply[8192];
	size_t count = 0;

	if (!wpa_request(iface, "LIST_NETWORKS", reply, sizeof(reply)))
		return 0;

	char *line = reply;
	bool first = true;
	while (line && *line && count < max_out) {
		char *nl = strchr(line, '\n');
		if (nl)
			*nl = '\0';
		if (first) {
			first = false;
			line = nl ? nl + 1 : NULL;
			continue;
		}
		char *t1 = strchr(line, '\t');
		if (!t1) {
			line = nl ? nl + 1 : NULL;
			continue;
		}
		*t1 = '\0';
		char *t2 = strchr(t1 + 1, '\t');
		if (!t2) {
			line = nl ? nl + 1 : NULL;
			continue;
		}
		*t2 = '\0';
		char *t3 = strchr(t2 + 1, '\t');
		const char *flags = "";
		if (t3) {
			*t3 = '\0';
			flags = t3 + 1;
		}

		struct wifi_saved_net *net = &out[count];
		memset(net, 0, sizeof(*net));
		net->id = atoi(line);
		decode_wpa_ssid(t1 + 1, net->ssid, sizeof(net->ssid));
		snprintf(net->bssid, sizeof(net->bssid), "%s", t2 + 1);
		snprintf(net->flags, sizeof(net->flags), "%s", flags);
		net->current = (strstr(flags, "[CURRENT]") != NULL);
		net->disabled = (strstr(flags, "[DISABLED]") != NULL);

		char pcmd[64], preply[64];
		snprintf(pcmd, sizeof(pcmd), "GET_NETWORK %d priority", net->id);
		if (wpa_request(iface, pcmd, preply, sizeof(preply)) &&
				strncmp(preply, "FAIL", 4) != 0)
			net->priority = atoi(preply);

		count++;
		line = nl ? nl + 1 : NULL;
	}
	return count;
}

static void parse_security_from_flags(const char *flags, char *out, size_t sz)
{
	if (strstr(flags, "SAE") || strstr(flags, "WPA3"))
		snprintf(out, sz, "WPA3");
	else if (strstr(flags, "WPA2") || strstr(flags, "RSN"))
		snprintf(out, sz, "WPA2");
	else if (strstr(flags, "WPA-"))
		snprintf(out, sz, "WPA");
	else if (strstr(flags, "WEP"))
		snprintf(out, sz, "WEP");
	else
		snprintf(out, sz, "OPEN");
}

size_t wifi_get_scan_results(const char *iface,
		struct wifi_scan_entry *out, size_t max_out)
{
	char reply[16384];
	struct wifi_saved_net saved[WIFI_MAX_SAVED];
	size_t nsaved = wifi_get_saved_networks(iface, saved, WIFI_MAX_SAVED);
	size_t count = 0;

	if (!wpa_request(iface, "SCAN_RESULTS", reply, sizeof(reply)))
		return 0;

	char *line = reply;
	bool first = true;
	while (line && *line) {
		char *nl = strchr(line, '\n');
		if (nl)
			*nl = '\0';
		if (first) {
			first = false;
			line = nl ? nl + 1 : NULL;
			continue;
		}
		/* Format: bssid / frequency / signal level / flags / ssid */
		char *t1 = strchr(line, '\t');
		char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
		char *t3 = t2 ? strchr(t2 + 1, '\t') : NULL;
		char *t4 = t3 ? strchr(t3 + 1, '\t') : NULL;
		if (!t4) {
			line = nl ? nl + 1 : NULL;
			continue;
		}
		*t1 = *t2 = *t3 = *t4 = '\0';

		char ssid[128];
		decode_wpa_ssid(t4 + 1, ssid, sizeof(ssid));
		if (!ssid[0]) {
			line = nl ? nl + 1 : NULL;
			continue;
		}

		int freq = atoi(t1 + 1);
		int sig = atoi(t2 + 1);
		const char *flags = t3 + 1;

		/* Deduplicate by SSID, keeping strongest AP */
		bool found = false;
		for (size_t i = 0; i < count; i++) {
			if (strcmp(out[i].ssid, ssid) == 0) {
				if (sig > out[i].signal_dbm) {
					snprintf(out[i].bssid, sizeof(out[i].bssid), "%.31s", line);
					out[i].freq_mhz = freq;
					out[i].signal_dbm = sig;
					snprintf(out[i].flags, sizeof(out[i].flags), "%.127s", flags);
					parse_security_from_flags(flags, out[i].security, sizeof(out[i].security));
				}
				found = true;
				break;
			}
		}
		if (!found && count < max_out) {
			struct wifi_scan_entry *e = &out[count];
			memset(e, 0, sizeof(*e));
			snprintf(e->bssid, sizeof(e->bssid), "%.31s", line);
			snprintf(e->ssid, sizeof(e->ssid), "%.127s", ssid);
			e->freq_mhz = freq;
			e->signal_dbm = sig;
			snprintf(e->flags, sizeof(e->flags), "%.127s", flags);
			parse_security_from_flags(flags, e->security, sizeof(e->security));
			e->saved_id = -1;
			for (size_t k = 0; k < nsaved; k++) {
				if (strcmp(saved[k].ssid, ssid) == 0) {
					e->is_saved = true;
					e->saved_id = saved[k].id;
					break;
				}
			}
			count++;
		}
		line = nl ? nl + 1 : NULL;
	}

	/* Sort by signal strength descending */
	for (size_t i = 1; i < count; i++) {
		struct wifi_scan_entry key = out[i];
		size_t j = i;
		while (j > 0 && out[j - 1].signal_dbm < key.signal_dbm) {
			out[j] = out[j - 1];
			j--;
		}
		out[j] = key;
	}
	return count;
}

static bool encode_wpa_hex(const char *s, char *hex_out, size_t hex_size)
{
	size_t len = strlen(s);

	if (len * 2 + 1 > hex_size)
		return false;
	static const char hd[] = "0123456789abcdef";
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		hex_out[i * 2] = hd[c >> 4];
		hex_out[i * 2 + 1] = hd[c & 0xf];
	}
	hex_out[len * 2] = '\0';
	return true;
}

static bool set_network_ssid(const char *iface, int net_id, const char *ssid)
{
	char hex[512];
	char cmd[640], reply[64];

	/* Hex-encoding SSID handles spaces, quotes, and UTF-8 safely without escaping ambiguity */
	if (!encode_wpa_hex(ssid, hex, sizeof(hex)))
		return false;
	if (snprintf(cmd, sizeof(cmd), "SET_NETWORK %d ssid %s",
			net_id, hex) >= (int)sizeof(cmd))
		return false;
	return wpa_request(iface, cmd, reply, sizeof(reply)) &&
		strncmp(reply, "OK", 2) == 0;
}

static bool set_network_psk(const char *iface, int net_id, const char *psk,
		char *err_buf, size_t err_size)
{
	char cmd[512], reply[64];

	if (!psk || !*psk || strcmp(psk, "-") == 0) {
		snprintf(cmd, sizeof(cmd), "SET_NETWORK %d key_mgmt NONE", net_id);
		if (!wpa_request(iface, cmd, reply, sizeof(reply)) ||
				strncmp(reply, "OK", 2) != 0) {
			if (err_buf)
				snprintf(err_buf, err_size, "failed to configure open network");
			return false;
		}
		return true;
	}

	size_t plen = strlen(psk);
	if (plen < 8 || plen > 63) {
		if (err_buf)
			snprintf(err_buf, err_size, "passphrase must be 8-63 characters");
		return false;
	}
	/* Reject control chars / double quotes / newlines in quoted PSK */
	for (size_t i = 0; i < plen; i++) {
		if ((unsigned char)psk[i] < 0x20 || psk[i] == '"' || psk[i] == '\\') {
			if (err_buf)
				snprintf(err_buf, err_size, "passphrase contains unsupported character");
			return false;
		}
	}

	snprintf(cmd, sizeof(cmd), "SET_NETWORK %d key_mgmt WPA-PSK SAE", net_id);
	if (!wpa_request(iface, cmd, reply, sizeof(reply)) || strncmp(reply, "OK", 2) != 0) {
		snprintf(cmd, sizeof(cmd), "SET_NETWORK %d key_mgmt WPA-PSK", net_id);
		(void)wpa_request(iface, cmd, reply, sizeof(reply));
	}
	if (snprintf(cmd, sizeof(cmd), "SET_NETWORK %d psk \"%s\"",
			net_id, psk) >= (int)sizeof(cmd))
		return false;
	if (!wpa_request(iface, cmd, reply, sizeof(reply)) ||
			strncmp(reply, "OK", 2) != 0) {
		if (err_buf)
			snprintf(err_buf, err_size, "wpa_supplicant rejected passphrase");
		return false;
	}
	return true;
}

bool wifi_connect_ssid(const char *iface, const char *ssid, const char *psk,
		char *err_buf, size_t err_size)
{
	struct wifi_saved_net saved[WIFI_MAX_SAVED];
	char cmd[128], reply[64];
	int net_id = -1;
	bool created = false;

	if (err_buf && err_size > 0)
		err_buf[0] = '\0';
	if (!iface || !*iface || !ssid || !*ssid) {
		if (err_buf)
			snprintf(err_buf, err_size, "missing interface or SSID");
		return false;
	}

	size_t nsaved = wifi_get_saved_networks(iface, saved, WIFI_MAX_SAVED);
	for (size_t i = 0; i < nsaved; i++) {
		if (strcmp(saved[i].ssid, ssid) == 0) {
			net_id = saved[i].id;
			break;
		}
	}

	if (net_id < 0) {
		if (!wpa_request(iface, "ADD_NETWORK", reply, sizeof(reply)) ||
				strncmp(reply, "FAIL", 4) == 0) {
			if (err_buf)
				snprintf(err_buf, err_size, "wpa_supplicant unavailable");
			return false;
		}
		net_id = atoi(reply);
		created = true;
		if (!set_network_ssid(iface, net_id, ssid)) {
			snprintf(cmd, sizeof(cmd), "REMOVE_NETWORK %d", net_id);
			(void)wpa_request(iface, cmd, NULL, 0);
			if (err_buf)
				snprintf(err_buf, err_size, "failed to set SSID");
			return false;
		}
	}

	if (created || (psk && *psk)) {
		if (!set_network_psk(iface, net_id, psk, err_buf, err_size)) {
			if (created) {
				snprintf(cmd, sizeof(cmd), "REMOVE_NETWORK %d", net_id);
				(void)wpa_request(iface, cmd, NULL, 0);
			}
			return false;
		}
	}

	snprintf(cmd, sizeof(cmd), "SET_NETWORK %d scan_ssid 1", net_id);
	(void)wpa_request(iface, cmd, reply, sizeof(reply));
	snprintf(cmd, sizeof(cmd), "ENABLE_NETWORK %d", net_id);
	(void)wpa_request(iface, cmd, reply, sizeof(reply));
	snprintf(cmd, sizeof(cmd), "SELECT_NETWORK %d", net_id);
	if (!wpa_request(iface, cmd, reply, sizeof(reply)) ||
			strncmp(reply, "OK", 2) != 0) {
		if (err_buf)
			snprintf(err_buf, err_size, "failed to select network");
		return false;
	}
	(void)wpa_request(iface, "SAVE_CONFIG", reply, sizeof(reply));
	return true;
}

bool wifi_select_saved(const char *iface, int net_id)
{
	char cmd[64], reply[64];

	snprintf(cmd, sizeof(cmd), "ENABLE_NETWORK %d", net_id);
	(void)wpa_request(iface, cmd, reply, sizeof(reply));
	snprintf(cmd, sizeof(cmd), "SELECT_NETWORK %d", net_id);
	if (!wpa_request(iface, cmd, reply, sizeof(reply)) ||
			strncmp(reply, "OK", 2) != 0)
		return false;
	(void)wpa_request(iface, "SAVE_CONFIG", reply, sizeof(reply));
	return true;
}

bool wifi_edit_saved(const char *iface, int net_id, const char *new_ssid,
		const char *new_psk, int new_priority, char *err_buf, size_t err_size)
{
	char cmd[128], reply[64];

	if (err_buf && err_size > 0)
		err_buf[0] = '\0';
	if (new_ssid && *new_ssid) {
		if (!set_network_ssid(iface, net_id, new_ssid)) {
			if (err_buf)
				snprintf(err_buf, err_size, "failed to update SSID");
			return false;
		}
	}
	if (new_psk && *new_psk) {
		if (!set_network_psk(iface, net_id, new_psk, err_buf, err_size))
			return false;
	}
	if (new_priority >= 0) {
		snprintf(cmd, sizeof(cmd), "SET_NETWORK %d priority %d", net_id, new_priority);
		if (!wpa_request(iface, cmd, reply, sizeof(reply)) ||
				strncmp(reply, "OK", 2) != 0) {
			if (err_buf)
				snprintf(err_buf, err_size, "failed to update priority");
			return false;
		}
	}
	(void)wpa_request(iface, "SAVE_CONFIG", reply, sizeof(reply));
	return true;
}

bool wifi_forget_saved(const char *iface, int net_id)
{
	char cmd[64], reply[64];

	snprintf(cmd, sizeof(cmd), "REMOVE_NETWORK %d", net_id);
	if (!wpa_request(iface, cmd, reply, sizeof(reply)) ||
			strncmp(reply, "OK", 2) != 0)
		return false;
	(void)wpa_request(iface, "SAVE_CONFIG", reply, sizeof(reply));
	return true;
}

bool wifi_disconnect(const char *iface)
{
	char reply[64];

	return wpa_request(iface, "DISCONNECT", reply, sizeof(reply)) &&
		strncmp(reply, "OK", 2) == 0;
}

const char *wifi_signal_bars(int dbm, bool has_signal)
{
	if (!has_signal)
		return "----";
	if (dbm >= -55)
		return "\xe2\x96\x82\xe2\x96\x84\xe2\x96\x86\xe2\x96\x88"; /* ▂▄▆█ */
	if (dbm >= -67)
		return "\xe2\x96\x82\xe2\x96\x84\xe2\x96\x86_"; /* ▂▄▆_ */
	if (dbm >= -77)
		return "\xe2\x96\x82\xe2\x96\x84__"; /* ▂▄__ */
	if (dbm >= -87)
		return "\xe2\x96\x82___"; /* ▂___ */
	return "____";
}

const char *wifi_freq_band(int freq_mhz)
{
	if (freq_mhz >= 5925)
		return "6 GHz";
	if (freq_mhz >= 4900)
		return "5 GHz";
	if (freq_mhz >= 2400)
		return "2.4 GHz";
	return "--";
}

int wifi_freq_to_channel(int freq_mhz)
{
	if (freq_mhz == 2484)
		return 14;
	if (freq_mhz >= 2412 && freq_mhz <= 2472)
		return (freq_mhz - 2407) / 5;
	if (freq_mhz >= 5000 && freq_mhz <= 5895)
		return (freq_mhz - 5000) / 5;
	if (freq_mhz >= 5955 && freq_mhz <= 7115)
		return (freq_mhz - 5950) / 5;
	return 0;
}

int wifi_open_rfkill_fd(void)
{
	const char *dev = getenv("CARDDECK_RFKILL_DEV");
	int fd;

	if (!dev || !*dev)
		dev = "/dev/rfkill";
	fd = open(dev, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return -1;
	/* Drain initial state snapshot so poll() only wakes on future changes */
	(void)wifi_drain_rfkill_fd(fd);
	return fd;
}

bool wifi_drain_rfkill_fd(int fd)
{
	struct rfkill_event ev;
	bool saw_wlan = false;

	if (fd < 0)
		return false;
	while (true) {
		ssize_t n = read(fd, &ev, sizeof(ev));
		if (n < (ssize_t)RFKILL_EVENT_SIZE_V1)
			break;
		if (ev.type == RFKILL_TYPE_WLAN || ev.type == RFKILL_TYPE_ALL)
			saw_wlan = true;
	}
	return saw_wlan;
}

int wifi_open_netlink_fd(void)
{
	struct sockaddr_nl addr;
	int fd;

	fd = socket(AF_NETLINK, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_ROUTE);
	if (fd < 0)
		return -1;
	memset(&addr, 0, sizeof(addr));
	addr.nl_family = AF_NETLINK;
	addr.nl_groups = RTMGRP_LINK | RTMGRP_IPV4_IFADDR | RTMGRP_IPV6_IFADDR;
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

bool wifi_drain_netlink_fd(int fd)
{
	char buf[4096];
	bool saw_any = false;

	if (fd < 0)
		return false;
	while (true) {
		ssize_t n = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
		if (n <= 0)
			break;
		saw_any = true;
	}
	return saw_any;
}

void wifi_wpa_monitor_init(struct wifi_wpa_monitor *m)
{
	memset(m, 0, sizeof(*m));
	m->fd = -1;
}

bool wifi_wpa_monitor_open(struct wifi_wpa_monitor *m, const char *iface)
{
	static unsigned int ev_seq = 0;
	struct sockaddr_un local, dest;
	char dest_path[PATH_MAX];
	const char *rt = getenv("XDG_RUNTIME_DIR");
	int fd;

	wifi_wpa_monitor_close(m);
	if (!iface || !*iface)
		return false;

	if (snprintf(dest_path, sizeof(dest_path), "%s/%s",
			wpa_ctrl_dir(), iface) >= (int)sizeof(dest_path))
		return false;
	if (strlen(dest_path) >= sizeof(dest.sun_path))
		return false;

	if (!rt || !*rt)
		rt = "/tmp";
	if (snprintf(m->local_path, sizeof(m->local_path), "%s/carddeck-wpa-ev-%ld-%u.sock",
			rt, (long)getpid(), ++ev_seq) >= (int)sizeof(m->local_path)) {
		m->local_path[0] = '\0';
		return false;
	}
	if (strlen(m->local_path) >= sizeof(local.sun_path)) {
		m->local_path[0] = '\0';
		return false;
	}

	fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) {
		m->local_path[0] = '\0';
		return false;
	}

	memset(&local, 0, sizeof(local));
	local.sun_family = AF_UNIX;
	memcpy(local.sun_path, m->local_path, strlen(m->local_path) + 1);
	unlink(m->local_path);
	if (bind(fd, (struct sockaddr *)&local, sizeof(local)) != 0) {
		close(fd);
		m->local_path[0] = '\0';
		return false;
	}
	(void)chmod(m->local_path, 0600);

	memset(&dest, 0, sizeof(dest));
	dest.sun_family = AF_UNIX;
	memcpy(dest.sun_path, dest_path, strlen(dest_path) + 1);
	if (connect(fd, (struct sockaddr *)&dest, sizeof(dest)) != 0) {
		close(fd);
		unlink(m->local_path);
		m->local_path[0] = '\0';
		return false;
	}

	if (send(fd, "ATTACH", 6, 0) != 6) {
		close(fd);
		unlink(m->local_path);
		m->local_path[0] = '\0';
		return false;
	}

	struct pollfd pfd = {fd, POLLIN, 0};
	char reply[128];
	bool ok = false;
	if (poll(&pfd, 1, 250) > 0 && (pfd.revents & POLLIN)) {
		ssize_t n = recv(fd, reply, sizeof(reply) - 1, MSG_DONTWAIT);
		if (n > 0) {
			reply[n] = '\0';
			ok = (strncmp(reply, "OK", 2) == 0);
		}
	}
	if (!ok) {
		close(fd);
		unlink(m->local_path);
		m->local_path[0] = '\0';
		return false;
	}

	m->fd = fd;
	snprintf(m->iface, sizeof(m->iface), "%.31s", iface);
	snprintf(m->dest_path, sizeof(m->dest_path), "%.255s", dest_path);
	struct stat dst_st;
	if (stat(dest_path, &dst_st) == 0) {
		m->dest_dev = (uint64_t)dst_st.st_dev;
		m->dest_ino = (uint64_t)dst_st.st_ino;
		m->dest_ctime_sec = (int64_t)dst_st.st_ctim.tv_sec;
		m->dest_ctime_nsec = (int64_t)dst_st.st_ctim.tv_nsec;
	}
	return true;
}

bool wifi_wpa_monitor_is_stale(const struct wifi_wpa_monitor *m)
{
	struct stat st;

	if (!m || m->fd < 0 || !m->dest_path[0])
		return true;
	if (stat(m->dest_path, &st) != 0)
		return true;
	return ((uint64_t)st.st_dev != m->dest_dev ||
		(uint64_t)st.st_ino != m->dest_ino ||
		(int64_t)st.st_ctim.tv_sec != m->dest_ctime_sec ||
		(int64_t)st.st_ctim.tv_nsec != m->dest_ctime_nsec);
}

unsigned int wifi_wpa_monitor_drain(struct wifi_wpa_monitor *m)
{
	char buf[1024];
	unsigned int mask = 0;

	if (!m || m->fd < 0)
		return 0;
	while (true) {
		ssize_t n = recv(m->fd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
		if (n <= 0)
			break;
		buf[n] = '\0';
		if (strstr(buf, "CTRL-EVENT-SCAN-RESULTS"))
			mask |= WIFI_EV_SCAN_RESULTS;
		if (strstr(buf, "CTRL-EVENT-SCAN-STARTED"))
			mask |= WIFI_EV_SCAN_STARTED;
		if (strstr(buf, "CTRL-EVENT-SCAN-FAILED"))
			mask |= WIFI_EV_SCAN_FAILED;
		if (strstr(buf, "CTRL-EVENT-TERMINATING"))
			mask |= WIFI_EV_TERMINATING | WIFI_EV_STATE_CHANGED;
		if (strstr(buf, "CTRL-EVENT-SSID-TEMP-DISABLED") ||
				strstr(buf, "CTRL-EVENT-ASSOC-REJECT"))
			mask |= WIFI_EV_AUTH_FAILED | WIFI_EV_STATE_CHANGED;
		if (strstr(buf, "CTRL-EVENT-CONNECTED") ||
				strstr(buf, "CTRL-EVENT-DISCONNECTED"))
			mask |= WIFI_EV_STATE_CHANGED;
	}
	return mask;
}

void wifi_wpa_monitor_close(struct wifi_wpa_monitor *m)
{
	if (!m)
		return;
	if (m->fd >= 0) {
		(void)send(m->fd, "DETACH", 6, MSG_DONTWAIT);
		close(m->fd);
		m->fd = -1;
	}
	if (m->local_path[0]) {
		unlink(m->local_path);
		m->local_path[0] = '\0';
	}
	m->iface[0] = '\0';
}
