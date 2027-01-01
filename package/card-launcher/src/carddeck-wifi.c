#define _POSIX_C_SOURCE 200809L

#include "wifi_ctl.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define HISTORY_MAX 300
#define SCAN_REFRESH_SEC 10

static volatile sig_atomic_t running = 1;
static volatile sig_atomic_t resized = 0;

static void handle_stop(int sig)
{
	(void)sig;
	running = 0;
}

static void handle_winch(int sig)
{
	(void)sig;
	resized = 1;
}

struct rf_details {
	char driver[64];
	char radio_gen[40];
	char chan_width[24];
	int channel;
	int freq_mhz;
	char txpower[24];
	char tx_bitrate[128];
	char rx_bitrate[128];
	char mlo_info[128];
	int signal_dbm;
	int signal_avg_dbm;
	int noise_dbm;
	bool has_signal;
	bool has_signal_avg;
	bool has_noise;
	uint64_t tx_packets;
	uint64_t tx_retries;
	uint64_t tx_failed;
	uint64_t rx_packets;
	uint64_t rx_drop_misc;
	uint64_t beacon_loss;
	bool has_station_stats;
	char expected_tput[32];
	char connected_time[32];
	char inactive_time[32];
};

static const char *iw_bin(void)
{
	const char *env = getenv("CARDDECK_IW_BIN");

	return (env && *env) ? env : "iw";
}

static void get_term_size(int *cols_out, int *rows_out)
{
	struct winsize ws;
	int cols = 0, rows = 0;

	if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col >= 40 && ws.ws_row >= 16) {
		cols = ws.ws_col;
		rows = ws.ws_row;
	} else {
		const char *ec = getenv("COLUMNS");
		const char *er = getenv("LINES");
		if (ec && *ec)
			cols = atoi(ec);
		if (er && *er)
			rows = atoi(er);
	}
	if (cols < 60)
		cols = 120;
	if (rows < 20)
		rows = 36;
	*cols_out = cols;
	*rows_out = rows;
}

static size_t utf8_decode(const char *s, uint32_t *cp)
{
	unsigned char c = (unsigned char)s[0];

	if (c < 0x80) {
		*cp = c;
		return 1;
	}
	if ((c & 0xE0) == 0xC0 && s[1]) {
		*cp = ((uint32_t)(c & 0x1F) << 6) | ((unsigned char)s[1] & 0x3F);
		return 2;
	}
	if ((c & 0xF0) == 0xE0 && s[1] && s[2]) {
		*cp = ((uint32_t)(c & 0x0F) << 12) |
			(((uint32_t)(unsigned char)s[1] & 0x3F) << 6) |
			((unsigned char)s[2] & 0x3F);
		return 3;
	}
	if ((c & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
		*cp = ((uint32_t)(c & 0x07) << 18) |
			(((uint32_t)(unsigned char)s[1] & 0x3F) << 12) |
			(((uint32_t)(unsigned char)s[2] & 0x3F) << 6) |
			((unsigned char)s[3] & 0x3F);
		return 4;
	}
	*cp = '?';
	return 1;
}

static int cp_width(uint32_t cp)
{
	if (cp == 0 || (cp >= 0x0300 && cp <= 0x036F))
		return 0;
	if ((cp >= 0x1100 && cp <= 0x115F) ||
			(cp >= 0x2E80 && cp <= 0xA4CF) ||
			(cp >= 0xAC00 && cp <= 0xD7A3) ||
			(cp >= 0xF900 && cp <= 0xFAFF) ||
			(cp >= 0xFE10 && cp <= 0xFE6F) ||
			(cp >= 0xFF00 && cp <= 0xFF60) ||
			(cp >= 0xFFE0 && cp <= 0xFFE6) ||
			cp >= 0x1F300)
		return 2;
	return 1;
}

static int visible_width(const char *s)
{
	int w = 0;

	while (s && *s) {
		if (*s == '\033' && s[1] == '[') {
			s += 2;
			while (*s && !((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z')))
				s++;
			if (*s)
				s++;
			continue;
		}
		uint32_t cp = 0;
		size_t n = utf8_decode(s, &cp);
		w += cp_width(cp);
		s += n;
	}
	return w;
}

static void print_repeat(const char *glyph, int count)
{
	for (int i = 0; i < count; i++)
		fputs(glyph, stdout);
}

static void print_clipped_padded(const char *s, int width)
{
	if (width <= 0)
		return;
	int vis = visible_width(s);
	if (vis <= width) {
		fputs(s, stdout);
		fputs("\033[0m", stdout);
		print_repeat(" ", width - vis);
		return;
	}

	int limit = width > 1 ? width - 1 : width;
	int used = 0;
	const char *p = s;

	while (*p) {
		if (*p == '\033' && p[1] == '[') {
			const char *start = p;
			p += 2;
			while (*p && !((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')))
				p++;
			if (*p)
				p++;
			fwrite(start, 1, (size_t)(p - start), stdout);
			continue;
		}
		uint32_t cp = 0;
		size_t n = utf8_decode(p, &cp);
		int cw = cp_width(cp);
		if (used + cw > limit)
			break;
		fwrite(p, 1, n, stdout);
		used += cw;
		p += n;
	}
	fputs("\033[0m", stdout);
	if (width > 1) {
		fputs("\xe2\x80\xa6", stdout); /* … */
		used += 1;
	}
	if (used < width)
		print_repeat(" ", width - used);
}

/* Format two-sided text (left-aligned + right-aligned) into dst within inner_w cols */
static void fmt_lr(char *dst, size_t dst_sz, int inner_w,
		const char *left, const char *right)
{
	if (!right || !*right) {
		snprintf(dst, dst_sz, "%s", left ? left : "");
		return;
	}
	int lw = visible_width(left);
	int rw = visible_width(right);
	int gap = inner_w - lw - rw;
	if (gap < 2)
		gap = 2;
	int pos = snprintf(dst, dst_sz, "%s", left ? left : "");
	if (pos < 0 || (size_t)pos >= dst_sz)
		return;
	for (int i = 0; i < gap && (size_t)pos + 1 < dst_sz; i++)
		dst[pos++] = ' ';
	snprintf(dst + pos, dst_sz - (size_t)pos, "%s", right);
}

static void print_border_line(const char *lc, const char *rc, int w,
		const char *left_title, const char *right_title)
{
	if (w < 4)
		return;
	fputs("\033[90m", stdout);
	fputs(lc, stdout);
	int used = 1;
	int right_need = (right_title && *right_title) ? visible_width(right_title) + 3 : 0;

	if (left_title && *left_title) {
		int avail = w - 2 - used - right_need;
		if (avail >= 4) {
			fputs("\xe2\x94\x80 \033[0m", stdout);
			used += 2;
			int lw = visible_width(left_title);
			if (lw > avail - 2)
				lw = avail - 2;
			print_clipped_padded(left_title, lw);
			fputs("\033[90m ", stdout);
			used += lw + 1;
		}
	}

	int rem = w - 1 - used - right_need;
	if (rem > 0) {
		print_repeat("\xe2\x94\x80", rem);
		used += rem;
	}

	if (right_title && *right_title && used + right_need <= w - 1) {
		int rw = visible_width(right_title);
		fputs(" \033[0m", stdout);
		print_clipped_padded(right_title, rw);
		fputs("\033[90m \xe2\x94\x80", stdout);
		used += right_need;
	}

	if (used < w - 1)
		print_repeat("\xe2\x94\x80", w - 1 - used);
	fputs(rc, stdout);
	fputs("\033[0m", stdout);
}

static bool run_cmd_capture(char *const argv[], char *buf, size_t buf_size)
{
	int pipefd[2];
	pid_t pid;

	buf[0] = '\0';
	if (pipe(pipefd) != 0)
		return false;
	pid = fork();
	if (pid < 0) {
		close(pipefd[0]);
		close(pipefd[1]);
		return false;
	}
	if (pid == 0) {
		int devnull = open("/dev/null", O_RDWR);
		close(pipefd[0]);
		dup2(pipefd[1], STDOUT_FILENO);
		close(pipefd[1]);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			dup2(devnull, STDERR_FILENO);
			if (devnull > 2)
				close(devnull);
		}
		execvp(argv[0], argv);
		_exit(127);
	}
	close(pipefd[1]);

	size_t used = 0;
	while (used + 1 < buf_size) {
		ssize_t n = read(pipefd[0], buf + used, buf_size - 1 - used);
		if (n <= 0) {
			if (n < 0 && errno == EINTR)
				continue;
			break;
		}
		used += (size_t)n;
	}
	close(pipefd[0]);
	buf[used] = '\0';

	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	return WIFEXITED(status) && WEXITSTATUS(status) == 0 && used > 0;
}

static void trim_leading(const char **p)
{
	while (**p && isspace((unsigned char)**p))
		(*p)++;
}

static void detect_radio_generation(const char *tx_rate, const char *rx_rate,
		int freq_mhz, char *out, size_t sz)
{
	const char *a = tx_rate ? tx_rate : "";
	const char *b = rx_rate ? rx_rate : "";

	if (strstr(a, "EHT-MCS") || strstr(b, "EHT-MCS") ||
			strstr(a, "320MHz") || strstr(b, "320MHz")) {
		snprintf(out, sz, "Wi-Fi 7 (802.11be / EHT)");
	} else if (strstr(a, "HE-MCS") || strstr(b, "HE-MCS")) {
		snprintf(out, sz, freq_mhz >= 5925 ?
			"Wi-Fi 6E (802.11ax / HE)" : "Wi-Fi 6 (802.11ax / HE)");
	} else if (strstr(a, "VHT-MCS") || strstr(b, "VHT-MCS")) {
		snprintf(out, sz, "Wi-Fi 5 (802.11ac / VHT)");
	} else if (strstr(a, "MCS") || strstr(b, "MCS")) {
		snprintf(out, sz, "Wi-Fi 4 (802.11n / HT)");
	} else if (freq_mhz >= 4900) {
		snprintf(out, sz, "802.11a");
	} else if (freq_mhz >= 2400) {
		snprintf(out, sz, "802.11b/g");
	} else {
		snprintf(out, sz, "--");
	}
}

static void detect_driver_name(const char *iface, char *out, size_t sz)
{
	const char *sys_net = getenv("CARDDECK_NET_SYSFS");
	char path[PATH_MAX], link[PATH_MAX];
	ssize_t n;

	out[0] = '\0';
	if (!sys_net || !*sys_net)
		sys_net = "/sys/class/net";
	if (snprintf(path, sizeof(path), "%s/%s/device/driver",
			sys_net, iface) >= (int)sizeof(path))
		return;
	n = readlink(path, link, sizeof(link) - 1);
	if (n <= 0)
		return;
	link[n] = '\0';
	const char *slash = strrchr(link, '/');
	snprintf(out, sz, "%s", slash ? slash + 1 : link);
}

static void parse_iw_width_from_rate(const char *rate, char *out, size_t sz)
{
	static const char *const widths[] = {
		"320MHz", "160MHz", "80+80MHz", "80MHz", "40MHz", "20MHz"
	};

	if (out[0])
		return;
	for (size_t i = 0; i < sizeof(widths) / sizeof(widths[0]); i++) {
		if (strstr(rate, widths[i])) {
			snprintf(out, sz, "%s", widths[i]);
			return;
		}
	}
}

static void collect_rf_details(const struct wifi_status *st, struct rf_details *rf)
{
	char buf[16384];

	memset(rf, 0, sizeof(*rf));
	rf->freq_mhz = st->freq_mhz;
	rf->channel = wifi_freq_to_channel(st->freq_mhz);
	if (st->has_signal) {
		rf->signal_dbm = st->signal_dbm;
		rf->has_signal = true;
	}
	if (st->has_noise) {
		rf->noise_dbm = st->noise_dbm;
		rf->has_noise = true;
	}
	if (!st->has_wifi || !st->iface[0])
		return;

	detect_driver_name(st->iface, rf->driver, sizeof(rf->driver));

	/* 1. iw dev <iface> info -> channel, width, txpower */
	char *info_argv[] = {(char *)iw_bin(), "dev", (char *)st->iface, "info", NULL};
	if (run_cmd_capture(info_argv, buf, sizeof(buf))) {
		char *line = buf;
		while (line && *line) {
			char *nl = strchr(line, '\n');
			if (nl)
				*nl = '\0';
			const char *p = line;
			trim_leading(&p);
			if (strncmp(p, "channel ", 8) == 0) {
				int ch = 0, freq = 0;
				if (sscanf(p, "channel %d (%d MHz)", &ch, &freq) >= 1) {
					if (ch > 0)
						rf->channel = ch;
					if (freq > 0)
						rf->freq_mhz = freq;
				}
				const char *w = strstr(p, "width:");
				if (w) {
					w += 6;
					trim_leading(&w);
					char wtok[24] = "";
					if (sscanf(w, "%23[^,\n]", wtok) == 1)
						snprintf(rf->chan_width, sizeof(rf->chan_width), "%s", wtok);
				}
			} else if (strncmp(p, "txpower ", 8) == 0) {
				snprintf(rf->txpower, sizeof(rf->txpower), "%.23s", p + 8);
			}
			line = nl ? nl + 1 : NULL;
		}
	}

	/* 2. iw dev <iface> link -> freq, signal, tx/rx bitrate, MLO/EHT link info */
	char *link_argv[] = {(char *)iw_bin(), "dev", (char *)st->iface, "link", NULL};
	if (run_cmd_capture(link_argv, buf, sizeof(buf))) {
		char *line = buf;
		int mlo_links = 0;
		while (line && *line) {
			char *nl = strchr(line, '\n');
			if (nl)
				*nl = '\0';
			const char *p = line;
			trim_leading(&p);
			if (strncmp(p, "freq:", 5) == 0) {
				int f = atoi(p + 5);
				if (f > 0) {
					rf->freq_mhz = f;
					if (!rf->channel)
						rf->channel = wifi_freq_to_channel(f);
				}
			} else if (strncmp(p, "signal:", 7) == 0) {
				int s = atoi(p + 7);
				if (s < 0 && s > -130) {
					rf->signal_dbm = s;
					rf->has_signal = true;
				}
			} else if (strncmp(p, "tx bitrate:", 11) == 0) {
				const char *v = p + 11;
				trim_leading(&v);
				snprintf(rf->tx_bitrate, sizeof(rf->tx_bitrate), "%.127s", v);
			} else if (strncmp(p, "rx bitrate:", 11) == 0) {
				const char *v = p + 11;
				trim_leading(&v);
				snprintf(rf->rx_bitrate, sizeof(rf->rx_bitrate), "%.127s", v);
			} else if (strncmp(p, "MLD ", 4) == 0 || strncmp(p, "Link ", 5) == 0) {
				mlo_links++;
				if (!rf->mlo_info[0])
					snprintf(rf->mlo_info, sizeof(rf->mlo_info), "%.120s", p);
			}
			line = nl ? nl + 1 : NULL;
		}
		if (mlo_links > 1) {
			char tmp[128];
			snprintf(tmp, sizeof(tmp), "MLO active (%d links)", mlo_links);
			snprintf(rf->mlo_info, sizeof(rf->mlo_info), "%s", tmp);
		}
	}

	/* 3. iw dev <iface> station dump -> retry/fail/drop/beacon_loss/signal_avg/expected_tput */
	char *sta_argv[] = {(char *)iw_bin(), "dev", (char *)st->iface, "station", "dump", NULL};
	if (run_cmd_capture(sta_argv, buf, sizeof(buf))) {
		char *line = buf;
		while (line && *line) {
			char *nl = strchr(line, '\n');
			if (nl)
				*nl = '\0';
			const char *p = line;
			trim_leading(&p);
			unsigned long long ull = 0;
			int iv = 0;
			if (sscanf(p, "tx packets: %llu", &ull) == 1) {
				rf->tx_packets = (uint64_t)ull;
				rf->has_station_stats = true;
			} else if (sscanf(p, "tx retries: %llu", &ull) == 1) {
				rf->tx_retries = (uint64_t)ull;
				rf->has_station_stats = true;
			} else if (sscanf(p, "tx failed: %llu", &ull) == 1) {
				rf->tx_failed = (uint64_t)ull;
				rf->has_station_stats = true;
			} else if (sscanf(p, "rx packets: %llu", &ull) == 1) {
				rf->rx_packets = (uint64_t)ull;
				rf->has_station_stats = true;
			} else if (sscanf(p, "rx drop misc: %llu", &ull) == 1) {
				rf->rx_drop_misc = (uint64_t)ull;
				rf->has_station_stats = true;
			} else if (sscanf(p, "beacon loss: %llu", &ull) == 1) {
				rf->beacon_loss = (uint64_t)ull;
				rf->has_station_stats = true;
			} else if (sscanf(p, "signal avg: %d", &iv) == 1 && iv < 0 && iv > -130) {
				rf->signal_avg_dbm = iv;
				rf->has_signal_avg = true;
			} else if (strncmp(p, "tx bitrate:", 11) == 0 && !rf->tx_bitrate[0]) {
				const char *v = p + 11;
				trim_leading(&v);
				snprintf(rf->tx_bitrate, sizeof(rf->tx_bitrate), "%.127s", v);
			} else if (strncmp(p, "rx bitrate:", 11) == 0 && !rf->rx_bitrate[0]) {
				const char *v = p + 11;
				trim_leading(&v);
				snprintf(rf->rx_bitrate, sizeof(rf->rx_bitrate), "%.127s", v);
			} else if (strncmp(p, "expected throughput:", 20) == 0) {
				const char *v = p + 20;
				trim_leading(&v);
				snprintf(rf->expected_tput, sizeof(rf->expected_tput), "%.31s", v);
			} else if (strncmp(p, "connected time:", 15) == 0) {
				const char *v = p + 15;
				trim_leading(&v);
				snprintf(rf->connected_time, sizeof(rf->connected_time), "%.31s", v);
			} else if (strncmp(p, "inactive time:", 14) == 0) {
				const char *v = p + 14;
				trim_leading(&v);
				snprintf(rf->inactive_time, sizeof(rf->inactive_time), "%.31s", v);
			}
			line = nl ? nl + 1 : NULL;
		}
	}

	/* 4. iw dev <iface> survey dump -> noise floor (for SNR) if not already known */
	if (!rf->has_noise) {
		char *surv_argv[] = {(char *)iw_bin(), "dev", (char *)st->iface, "survey", "dump", NULL};
		if (run_cmd_capture(surv_argv, buf, sizeof(buf))) {
			char *line = buf;
			bool in_use = false;
			while (line && *line) {
				char *nl = strchr(line, '\n');
				if (nl)
					*nl = '\0';
				const char *p = line;
				trim_leading(&p);
				if (strncmp(p, "frequency:", 10) == 0) {
					in_use = (strstr(p, "[in use]") != NULL);
				} else if (in_use && strncmp(p, "noise:", 6) == 0) {
					int ns = atoi(p + 6);
					if (ns < 0 && ns > -130) {
						rf->noise_dbm = ns;
						rf->has_noise = true;
						break;
					}
				}
				line = nl ? nl + 1 : NULL;
			}
		}
	}

	parse_iw_width_from_rate(rf->tx_bitrate, rf->chan_width, sizeof(rf->chan_width));
	parse_iw_width_from_rate(rf->rx_bitrate, rf->chan_width, sizeof(rf->chan_width));
	if (!rf->chan_width[0] && rf->freq_mhz > 0)
		snprintf(rf->chan_width, sizeof(rf->chan_width), "20 MHz");
	detect_radio_generation(rf->tx_bitrate, rf->rx_bitrate, rf->freq_mhz,
		rf->radio_gen, sizeof(rf->radio_gen));
}

static void format_rate(double bytes_per_sec, char *out, size_t sz)
{
	double mbps = (bytes_per_sec * 8.0) / 1000000.0;

	if (mbps >= 1.0)
		snprintf(out, sz, "%.2f Mbps", mbps);
	else if (bytes_per_sec >= 1024.0)
		snprintf(out, sz, "%.1f KiB/s", bytes_per_sec / 1024.0);
	else
		snprintf(out, sz, "%.0f B/s", bytes_per_sec);
}

static void format_bytes(uint64_t bytes, char *out, size_t sz)
{
	if (bytes >= (uint64_t)1024 * 1024 * 1024)
		snprintf(out, sz, "%.2f GiB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
	else if (bytes >= (uint64_t)1024 * 1024)
		snprintf(out, sz, "%.2f MiB", (double)bytes / (1024.0 * 1024.0));
	else if (bytes >= 1024)
		snprintf(out, sz, "%.1f KiB", (double)bytes / 1024.0);
	else
		snprintf(out, sz, "%llu B", (unsigned long long)bytes);
}

static const char *spark_glyph(double frac)
{
	static const char *const blocks[9] = {
		" ",
		"\xe2\x96\x81", "\xe2\x96\x82", "\xe2\x96\x83", "\xe2\x96\x84",
		"\xe2\x96\x85", "\xe2\x96\x86", "\xe2\x96\x87", "\xe2\x96\x88"
	};
	if (frac <= 0.0)
		return blocks[0];
	int idx = (int)(frac * 8.0 + 0.5);
	if (idx < 1)
		idx = 1;
	if (idx > 8)
		idx = 8;
	return blocks[idx];
}

struct monitor_history {
	double rx_bps[HISTORY_MAX];
	double tx_bps[HISTORY_MAX];
	int sig_dbm[HISTORY_MAX];
	bool sig_valid[HISTORY_MAX];
	size_t head;
	size_t filled;
	struct wifi_net_counters prev;
	bool have_prev;
	struct timespec prev_ts;
};

static void history_push(struct monitor_history *h, double rx_bps, double tx_bps,
		int sig_dbm, bool has_sig)
{
	h->rx_bps[h->head] = rx_bps;
	h->tx_bps[h->head] = tx_bps;
	h->sig_dbm[h->head] = sig_dbm;
	h->sig_valid[h->head] = has_sig;
	h->head = (h->head + 1) % HISTORY_MAX;
	if (h->filled < HISTORY_MAX)
		h->filled++;
}

static bool history_sample_at(const struct monitor_history *h, size_t chart_cols,
		size_t col, size_t *idx_out)
{
	size_t vis = h->filled < chart_cols ? h->filled : chart_cols;
	if (col + vis < chart_cols)
		return false;
	size_t age_from_left = col - (chart_cols - vis);
	size_t oldest = (h->head + HISTORY_MAX - vis) % HISTORY_MAX;
	*idx_out = (oldest + age_from_left) % HISTORY_MAX;
	return true;
}

static void print_chart_axis_bottom(int box_w, size_t chart_cols)
{
	/* Matches row format: "│ %10s │<chart_cols> │" => 1 + 12 + 1 + chart_cols + 1 + 1 = box_w */
	char axis[HISTORY_MAX + 32];
	size_t span = chart_cols + 1;

	if (span >= sizeof(axis))
		span = sizeof(axis) - 1;
	memset(axis, '=', span);
	axis[span] = '\0';

	char lbl_left[24];
	snprintf(lbl_left, sizeof(lbl_left), " -%zus ", chart_cols);
	size_t ll = strlen(lbl_left);
	if (ll < span)
		memcpy(axis, lbl_left, ll);

	if (chart_cols >= 75) {
		size_t p60 = chart_cols - 60;
		const char *m60 = " -60s ";
		if (p60 > ll + 1 && p60 + strlen(m60) + 8 < span)
			memcpy(axis + p60, m60, strlen(m60));
	}
	if (chart_cols >= 45) {
		size_t p30 = chart_cols - 30;
		const char *m30 = " -30s ";
		if (p30 > ll + 1 && p30 + strlen(m30) + 6 < span)
			memcpy(axis + p30, m30, strlen(m30));
	}
	const char *mnow = " now ";
	if (span >= strlen(mnow) + 2)
		memcpy(axis + span - strlen(mnow), mnow, strlen(mnow));

	fputs("\033[90m\xe2\x94\x94", stdout);
	print_repeat("\xe2\x94\x80", 12);
	fputs("\xe2\x94\xb4", stdout);
	for (size_t i = 0; i < span; i++) {
		if (axis[i] == '=')
			fputs("\xe2\x94\x80", stdout);
		else
			putchar(axis[i]);
	}
	int written = 14 + (int)span;
	if (written < box_w - 1)
		print_repeat("\xe2\x94\x80", box_w - 1 - written);
	fputs("\xe2\x94\x98\033[0m\n", stdout);
}

static void render_throughput_box(const struct monitor_history *h,
		int box_w, int chart_h)
{
	size_t chart_cols = (box_w > 36) ? (size_t)(box_w - 16) : 20;
	if (chart_cols > HISTORY_MAX)
		chart_cols = HISTORY_MAX;

	size_t vis = h->filled < chart_cols ? h->filled : chart_cols;
	double peak = 1024.0;
	double rx_sum = 0.0, tx_sum = 0.0;
	double cur_rx = 0.0, cur_tx = 0.0;

	for (size_t i = 0; i < vis; i++) {
		size_t idx = (h->head + HISTORY_MAX - vis + i) % HISTORY_MAX;
		double total = h->rx_bps[idx] + h->tx_bps[idx];
		if (total > peak)
			peak = total;
		rx_sum += h->rx_bps[idx];
		tx_sum += h->tx_bps[idx];
		if (i + 1 == vis) {
			cur_rx = h->rx_bps[idx];
			cur_tx = h->tx_bps[idx];
		}
	}

	char rx_cur_s[32], tx_cur_s[32], rx_avg_s[32], tx_avg_s[32], peak_s[32], half_s[32];
	format_rate(cur_rx, rx_cur_s, sizeof(rx_cur_s));
	format_rate(cur_tx, tx_cur_s, sizeof(tx_cur_s));
	format_rate(vis ? rx_sum / (double)vis : 0.0, rx_avg_s, sizeof(rx_avg_s));
	format_rate(vis ? tx_sum / (double)vis : 0.0, tx_avg_s, sizeof(tx_avg_s));
	format_rate(peak, peak_s, sizeof(peak_s));
	format_rate(peak * 0.5, half_s, sizeof(half_s));

	char left_title[256], right_title[96];
	if (box_w >= 100) {
		snprintf(left_title, sizeof(left_title),
			"\033[1;33mThroughput History (%zus)\033[0m  "
			"\033[36mRX %s (avg %s)\033[0m  \033[35mTX %s (avg %s)\033[0m",
			chart_cols, rx_cur_s, rx_avg_s, tx_cur_s, tx_avg_s);
	} else {
		snprintf(left_title, sizeof(left_title),
			"\033[1;33mThroughput (%zus)\033[0m  \033[36mRX %s\033[0m  \033[35mTX %s\033[0m",
			chart_cols, rx_cur_s, tx_cur_s);
	}
	snprintf(right_title, sizeof(right_title), "\033[90mpeak %s\033[0m", peak_s);

	print_border_line("\xe2\x94\x8c", "\xe2\x94\x90", box_w, left_title, right_title);
	putchar('\n');

	int mid_row = chart_h / 2;
	for (int row = chart_h - 1; row >= 0; row--) {
		double row_low = (double)row / (double)chart_h;
		double row_high = (double)(row + 1) / (double)chart_h;
		const char *ylab = "";
		if (row == chart_h - 1)
			ylab = peak_s;
		else if (row == 0)
			ylab = "0";
		else if (chart_h >= 5 && row == mid_row)
			ylab = half_s;

		printf("\033[90m\xe2\x94\x82 %10s \xe2\x94\x82\033[0m", ylab);
		for (size_t col = 0; col < chart_cols; col++) {
			size_t idx = 0;
			if (!history_sample_at(h, chart_cols, col, &idx)) {
				putchar(' ');
				continue;
			}
			double rx = h->rx_bps[idx];
			double tx = h->tx_bps[idx];
			double frac = (rx + tx) / peak;
			if (frac <= row_low) {
				putchar(' ');
			} else {
				double local = (frac >= row_high) ? 1.0 :
					(frac - row_low) / (row_high - row_low);
				const char *color = (tx > rx) ? "\033[35m" : "\033[36m";
				printf("%s%s\033[0m", color, spark_glyph(local));
			}
		}
		printf(" \033[90m\xe2\x94\x82\033[0m\n");
	}
	print_chart_axis_bottom(box_w, chart_cols);
}

static void render_signal_box(const struct monitor_history *h,
		int box_w, int sig_h)
{
	size_t chart_cols = (box_w > 36) ? (size_t)(box_w - 16) : 20;
	if (chart_cols > HISTORY_MAX)
		chart_cols = HISTORY_MAX;

	size_t vis = h->filled < chart_cols ? h->filled : chart_cols;
	int smin = 0, smax = -200, scur = 0;
	long ssum = 0;
	size_t scnt = 0;
	bool any_sig = false;

	for (size_t i = 0; i < vis; i++) {
		size_t idx = (h->head + HISTORY_MAX - vis + i) % HISTORY_MAX;
		if (!h->sig_valid[idx])
			continue;
		int v = h->sig_dbm[idx];
		if (!any_sig) {
			smin = smax = v;
			any_sig = true;
		} else {
			if (v < smin)
				smin = v;
			if (v > smax)
				smax = v;
		}
		scur = v;
		ssum += v;
		scnt++;
	}

	/* Auto-scale vertical axis around observed dBm range (min 16 dB span) */
	int top_dbm = -30, bot_dbm = -95;
	if (any_sig) {
		top_dbm = smax + 4;
		bot_dbm = smin - 6;
		if (top_dbm - bot_dbm < 16) {
			int pad = (16 - (top_dbm - bot_dbm)) / 2;
			top_dbm += pad;
			bot_dbm -= pad;
		}
		if (top_dbm > 0)
			top_dbm = 0;
		if (bot_dbm < -110)
			bot_dbm = -110;
		if (top_dbm <= bot_dbm)
			top_dbm = bot_dbm + 10;
	}

	char left_title[192], right_title[96];
	if (any_sig) {
		int avg_dbm = (int)(ssum / (long)scnt);
		const char *cc = scur >= -65 ? "\033[32m" : (scur >= -78 ? "\033[33m" : "\033[31m");
		snprintf(left_title, sizeof(left_title),
			"\033[1;33mSignal History (%zus)\033[0m  %scur %d dBm\033[0m  \033[90mavg %d dBm\033[0m",
			chart_cols, cc, scur, avg_dbm);
		snprintf(right_title, sizeof(right_title), "\033[90m[%d..%d dBm]\033[0m", smin, smax);
	} else {
		snprintf(left_title, sizeof(left_title),
			"\033[1;33mSignal History (%zus)\033[0m  \033[90mno RSSI samples\033[0m",
			chart_cols);
		right_title[0] = '\0';
	}

	print_border_line("\xe2\x94\x8c", "\xe2\x94\x90", box_w, left_title, right_title);
	putchar('\n');

	if (sig_h < 1)
		sig_h = 1;
	int mid_row = sig_h / 2;
	char top_lbl[20], mid_lbl[20], bot_lbl[20];
	snprintf(top_lbl, sizeof(top_lbl), "%d dBm", top_dbm);
	snprintf(mid_lbl, sizeof(mid_lbl), "%d dBm", (top_dbm + bot_dbm) / 2);
	snprintf(bot_lbl, sizeof(bot_lbl), "%d dBm", bot_dbm);

	for (int row = sig_h - 1; row >= 0; row--) {
		double row_low = (double)row / (double)sig_h;
		double row_high = (double)(row + 1) / (double)sig_h;
		const char *ylab = "";
		if (sig_h == 1)
			ylab = any_sig ? top_lbl : "dBm";
		else if (row == sig_h - 1)
			ylab = top_lbl;
		else if (row == 0)
			ylab = bot_lbl;
		else if (sig_h >= 5 && row == mid_row)
			ylab = mid_lbl;

		printf("\033[90m\xe2\x94\x82 %10s \xe2\x94\x82\033[0m", ylab);
		for (size_t col = 0; col < chart_cols; col++) {
			size_t idx = 0;
			if (!history_sample_at(h, chart_cols, col, &idx)) {
				putchar(' ');
				continue;
			}
			if (!h->sig_valid[idx]) {
				putchar(row == 0 ? '.' : ' ');
				continue;
			}
			int dbm = h->sig_dbm[idx];
			double frac = (double)(dbm - bot_dbm) / (double)(top_dbm - bot_dbm);
			if (frac < 0.04)
				frac = 0.04;
			if (frac > 1.0)
				frac = 1.0;
			if (frac <= row_low) {
				putchar(' ');
			} else {
				double local = (frac >= row_high) ? 1.0 :
					(frac - row_low) / (row_high - row_low);
				const char *scol = dbm >= -65 ? "\033[32m" :
					(dbm >= -78 ? "\033[33m" : "\033[31m");
				printf("%s%s\033[0m", scol, spark_glyph(local));
			}
		}
		printf(" \033[90m\xe2\x94\x82\033[0m\n");
	}
	print_chart_axis_bottom(box_w, chart_cols);
}

static const char *err_rate_color(double pct)
{
	if (pct >= 10.0)
		return "\033[31m";
	if (pct >= 2.0)
		return "\033[33m";
	return "\033[32m";
}

#define PANE_ROWS 12

static void build_left_pane(const struct wifi_status *st, const struct rf_details *rf,
		int inner_w, char lines[PANE_ROWS][320], bool is_div[PANE_ROWS],
		char div_title[64], char div_right[64])
{
	for (int i = 0; i < PANE_ROWS; i++) {
		lines[i][0] = '\0';
		is_div[i] = false;
	}
	div_title[0] = '\0';
	div_right[0] = '\0';

	if (!st->has_wifi) {
		snprintf(lines[0], 320, "Interface: \033[33mnone (no wireless adapter)\033[0m");
		snprintf(lines[1], 320, "Wired NIC: %s", st->eth_iface[0] ? st->eth_iface : "--");
		snprintf(lines[2], 320, "Wired v4 : %s", st->eth_ipv4[0] ? st->eth_ipv4 : "--");
		snprintf(lines[3], 320, "Wired v6 : %s", st->eth_ipv6[0] ? st->eth_ipv6 : "--");
	} else {
		char lbuf[192], rbuf[128];
		snprintf(lbuf, sizeof(lbuf), "Interface: \033[1m%s\033[0m (%s)",
			st->iface, rf->driver[0] ? rf->driver : "wireless");
		snprintf(rbuf, sizeof(rbuf), "rfkill: %s",
			(st->rfkill_hard || st->rfkill_soft) ? "\033[31mBLOCKED\033[0m" : "\033[32munblocked\033[0m");
		fmt_lr(lines[0], 320, inner_w, lbuf, rbuf);

		const char *st_col = st->connected ? "\033[1;32m" : "\033[33m";
		snprintf(lbuf, sizeof(lbuf), "State    : %s%s\033[0m",
			st_col, st->state[0] ? st->state : "DISCONNECTED");
		if (rf->connected_time[0])
			snprintf(rbuf, sizeof(rbuf), "Conn: %s", rf->connected_time);
		else
			rbuf[0] = '\0';
		fmt_lr(lines[1], 320, inner_w, lbuf, rbuf);

		snprintf(lbuf, sizeof(lbuf), "SSID     : \033[1m%s\033[0m",
			st->ssid[0] ? st->ssid : "--");
		snprintf(rbuf, sizeof(rbuf), "BSSID: %s", st->bssid[0] ? st->bssid : "--");
		fmt_lr(lines[2], 320, inner_w, lbuf, rbuf);

		snprintf(lines[3], 320, "Auth/Ciph: %s / %s",
			st->key_mgmt[0] ? st->key_mgmt : "--",
			st->pairwise_cipher[0] ? st->pairwise_cipher : "--");
		snprintf(lines[4], 320, "IPv4     : %s", st->ipv4[0] ? st->ipv4 : "--");
		snprintf(lines[5], 320, "IPv6     : %s", st->ipv6[0] ? st->ipv6 : "--");
	}

	is_div[6] = true;
	snprintf(div_title, 64, "\033[1;33mRadio & PHY Negotiation\033[0m");
	snprintf(div_right, 64, "\033[90m%s\033[0m", wifi_freq_band(rf->freq_mhz));

	char lbuf[192], rbuf[128];
	snprintf(lbuf, sizeof(lbuf), "Radio    : \033[36m%s\033[0m",
		rf->radio_gen[0] ? rf->radio_gen : "--");
	snprintf(rbuf, sizeof(rbuf), "Band: %s", wifi_freq_band(rf->freq_mhz));
	fmt_lr(lines[7], 320, inner_w, lbuf, rbuf);

	snprintf(lbuf, sizeof(lbuf), "Channel  : ch %d (%d MHz) %s",
		rf->channel, rf->freq_mhz,
		rf->chan_width[0] ? rf->chan_width : "--");
	snprintf(rbuf, sizeof(rbuf), "TX Pwr: %s", rf->txpower[0] ? rf->txpower : "--");
	fmt_lr(lines[8], 320, inner_w, lbuf, rbuf);

	snprintf(lines[9], 320, "TX Rate  : %s", rf->tx_bitrate[0] ? rf->tx_bitrate : "--");
	snprintf(lines[10], 320, "RX Rate  : %s", rf->rx_bitrate[0] ? rf->rx_bitrate : "--");

	snprintf(lbuf, sizeof(lbuf), "MLO/Link : %s",
		rf->mlo_info[0] ? rf->mlo_info : "single-link");
	snprintf(rbuf, sizeof(rbuf), "Est.Tput: %s",
		rf->expected_tput[0] ? rf->expected_tput : "--");
	fmt_lr(lines[11], 320, inner_w, lbuf, rbuf);
}

static void build_right_pane(const struct wifi_status *st, const struct rf_details *rf,
		const struct wifi_net_counters *cnt,
		const struct wifi_scan_entry *scans, size_t scan_count,
		bool scan_pending, long scan_elapsed, int inner_w,
		char lines[PANE_ROWS][320], bool is_div[PANE_ROWS],
		char div_title[64], char div_right[64])
{
	for (int i = 0; i < PANE_ROWS; i++) {
		lines[i][0] = '\0';
		is_div[i] = false;
	}

	char sig_s[64] = "--", noise_s[24] = "--", snr_s[24] = "--";
	if (rf->has_signal) {
		const char *sc = rf->signal_dbm >= -65 ? "\033[32m" :
			(rf->signal_dbm >= -78 ? "\033[33m" : "\033[31m");
		if (rf->has_signal_avg)
			snprintf(sig_s, sizeof(sig_s), "%s%s %d dBm\033[0m (avg %d)",
				sc, wifi_signal_bars(rf->signal_dbm, true),
				rf->signal_dbm, rf->signal_avg_dbm);
		else
			snprintf(sig_s, sizeof(sig_s), "%s%s %d dBm\033[0m",
				sc, wifi_signal_bars(rf->signal_dbm, true), rf->signal_dbm);
	}
	if (rf->has_noise)
		snprintf(noise_s, sizeof(noise_s), "%d", rf->noise_dbm);
	if (rf->has_signal && rf->has_noise)
		snprintf(snr_s, sizeof(snr_s), "%d dB", rf->signal_dbm - rf->noise_dbm);

	char lbuf[192], rbuf[128];
	snprintf(lbuf, sizeof(lbuf), "Signal   : %s", sig_s);
	snprintf(rbuf, sizeof(rbuf), "Noise %s  SNR: %s", noise_s, snr_s);
	fmt_lr(lines[0], 320, inner_w, lbuf, rbuf);

	if (rf->has_station_stats) {
		double retry_pct = rf->tx_packets > 0 ?
			100.0 * (double)rf->tx_retries / (double)rf->tx_packets : 0.0;
		double fail_pct = rf->tx_packets > 0 ?
			100.0 * (double)rf->tx_failed / (double)rf->tx_packets : 0.0;
		double drop_pct = rf->rx_packets > 0 ?
			100.0 * (double)rf->rx_drop_misc / (double)rf->rx_packets : 0.0;

		snprintf(lines[1], 320, "TX Errors: %sretries %llu (%.2f%%)\033[0m  %sfailed %llu (%.2f%%)\033[0m",
			err_rate_color(retry_pct), (unsigned long long)rf->tx_retries, retry_pct,
			err_rate_color(fail_pct), (unsigned long long)rf->tx_failed, fail_pct);
		snprintf(lines[2], 320, "RX / Link: %srx_drop %llu (%.2f%%)\033[0m beacon loss %llu idle %s",
			err_rate_color(drop_pct), (unsigned long long)rf->rx_drop_misc, drop_pct,
			(unsigned long long)rf->beacon_loss,
			rf->inactive_time[0] ? rf->inactive_time : "--");
	} else {
		snprintf(lines[1], 320, "TX Errors: \033[90m(no station statistics)\033[0m");
		snprintf(lines[2], 320, "RX / Link: \033[90m--\033[0m");
	}

	if (cnt->valid) {
		char rxb[24], txb[24];
		format_bytes(cnt->rx_bytes, rxb, sizeof(rxb));
		format_bytes(cnt->tx_bytes, txb, sizeof(txb));
		snprintf(lines[3], 320, "NIC RX   : \033[36m%-9s\033[0m (%llu pkts, %llu err, %llu drop)",
			rxb, (unsigned long long)cnt->rx_packets,
			(unsigned long long)cnt->rx_errors,
			(unsigned long long)cnt->rx_dropped);
		snprintf(lines[4], 320, "NIC TX   : \033[35m%-9s\033[0m (%llu pkts, %llu err, %llu drop)",
			txb, (unsigned long long)cnt->tx_packets,
			(unsigned long long)cnt->tx_errors,
			(unsigned long long)cnt->tx_dropped);
	} else {
		snprintf(lines[3], 320, "NIC RX   : --");
		snprintf(lines[4], 320, "NIC TX   : --");
	}

	/* Count co-channel neighbors on our active channel */
	int co_ch = 0;
	for (size_t i = 0; i < scan_count; i++) {
		int ch = wifi_freq_to_channel(scans[i].freq_mhz);
		if (rf->channel > 0 && ch == rf->channel)
			co_ch++;
	}

	is_div[5] = true;
	snprintf(div_title, 64, "\033[1;33mNearby APs\033[0m \033[90m([s] scan)\033[0m");
	if (scan_pending) {
		if (scan_elapsed > 0)
			snprintf(div_right, 64, "\033[33mScanning... (%lds)\033[0m", scan_elapsed);
		else
			snprintf(div_right, 64, "\033[33mScanning...\033[0m");
	} else if (rf->channel > 0 && scan_count > 0)
		snprintf(div_right, 64, "\033[90m%zu APs  ch %d: %d\033[0m",
			scan_count, rf->channel, co_ch);
	else
		snprintf(div_right, 64, "\033[90m%zu APs\033[0m", scan_count);

	int ssid_w = inner_w - 36;
	if (ssid_w < 10)
		ssid_w = 10;
	if (ssid_w > 28)
		ssid_w = 28;

	snprintf(lines[6], 320, "\033[90m  %-*s %3s %7s %-13s %s\033[0m",
		ssid_w, "SSID", "Ch", "Band", "Signal", "Sec");

	if (!st->has_wifi) {
		snprintf(lines[7], 320, "  \033[90m(no wireless interface)\033[0m");
		return;
	}
	if (scan_count == 0) {
		snprintf(lines[7], 320, "  \033[90m(no cached APs — press [s] to scan)\033[0m");
		return;
	}

	for (size_t i = 0; i < 5 && i < scan_count; i++) {
		const struct wifi_scan_entry *e = &scans[i];
		int ch = wifi_freq_to_channel(e->freq_mhz);
		bool is_cur = (st->connected && st->ssid[0] && strcmp(e->ssid, st->ssid) == 0);
		bool same_ch = (!is_cur && rf->channel > 0 && ch == rf->channel);
		const char *sc = e->signal_dbm >= -65 ? "\033[32m" :
			(e->signal_dbm >= -78 ? "\033[33m" : "\033[31m");

		const char *raw_ssid = e->ssid[0] ? e->ssid : "<hidden>";
		char short_ssid[96];
		size_t out_len = 0;
		int col_used = 0;
		const char *sp = raw_ssid;
		while (*sp && out_len + 5 < sizeof(short_ssid)) {
			uint32_t cp = 0;
			size_t n = utf8_decode(sp, &cp);
			int cw = cp_width(cp);
			if (col_used + cw > ssid_w)
				break;
			memcpy(short_ssid + out_len, sp, n);
			out_len += n;
			col_used += cw;
			sp += n;
		}
		while (col_used < ssid_w && out_len + 1 < sizeof(short_ssid)) {
			short_ssid[out_len++] = ' ';
			col_used++;
		}
		short_ssid[out_len] = '\0';

		snprintf(lines[7 + i], 320,
			"%s%s\033[0m %s%3d\033[0m %7s %s%s %4d dBm\033[0m %-6.6s",
			is_cur ? "\033[1;32m* " : "  ",
			short_ssid,
			same_ch ? "\033[33m" : "\033[0m", ch,
			wifi_freq_band(e->freq_mhz),
			sc, wifi_signal_bars(e->signal_dbm, true), e->signal_dbm,
			e->security[0] ? e->security : "--");
	}
}

static void render_monitor(const struct wifi_status *st, const struct rf_details *rf,
		const struct wifi_net_counters *cnt, const struct monitor_history *h,
		const struct wifi_scan_entry *scans, size_t scan_count,
		bool scan_pending, long scan_elapsed)
{
	int cols = 120, rows = 36;
	get_term_size(&cols, &rows);

	printf("\033[H\033[?25l");

	/* Full-width header bar */
	char hdr_left[192], hdr_line[384];
	const char *hdr_right = "\033[90m[s] Scan  [r] Reset  [q] Close\033[0m";
	if (st->has_wifi) {
		const char *sc = st->connected ? "\033[1;32m" : "\033[33m";
		snprintf(hdr_left, sizeof(hdr_left),
			"\033[1;36mCARD-DECK: WIFI MONITOR\033[0m  \033[90m%s\033[0m  %s%s\033[0m",
			st->iface, sc, st->state[0] ? st->state : "DISCONNECTED");
	} else {
		snprintf(hdr_left, sizeof(hdr_left),
			"\033[1;36mCARD-DECK: WIFI MONITOR\033[0m  \033[33mno wireless adapter\033[0m");
	}
	fmt_lr(hdr_line, sizeof(hdr_line), cols, hdr_left, hdr_right);
	print_clipped_padded(hdr_line, cols);
	putchar('\n');

	if (cols >= 100) {
		int left_w = (cols >= 120) ? (cols - 1) / 2 + 2 : (cols - 1) / 2;
		int right_w = cols - 1 - left_w;
		char left_lines[PANE_ROWS][320], right_lines[PANE_ROWS][320];
		bool left_div[PANE_ROWS], right_div[PANE_ROWS];
		char ldiv_t[64], ldiv_r[64], rdiv_t[64], rdiv_r[64];

		build_left_pane(st, rf, left_w - 4, left_lines, left_div, ldiv_t, ldiv_r);
		build_right_pane(st, rf, cnt, scans, scan_count, scan_pending, scan_elapsed,
			right_w - 4, right_lines, right_div, rdiv_t, rdiv_r);

		print_border_line("\xe2\x94\x8c", "\xe2\x94\x90", left_w,
			"\033[1;33mLink & Identity\033[0m", NULL);
		putchar(' ');
		print_border_line("\xe2\x94\x8c", "\xe2\x94\x90", right_w,
			"\033[1;33mSignal Quality & Error Statistics\033[0m", NULL);
		putchar('\n');

		for (int i = 0; i < PANE_ROWS; i++) {
			if (left_div[i]) {
				print_border_line("\xe2\x94\x9c", "\xe2\x94\xa4", left_w, ldiv_t, ldiv_r);
			} else {
				fputs("\033[90m\xe2\x94\x82\033[0m ", stdout);
				print_clipped_padded(left_lines[i], left_w - 4);
				fputs(" \033[90m\xe2\x94\x82\033[0m", stdout);
			}
			putchar(' ');
			if (right_div[i]) {
				print_border_line("\xe2\x94\x9c", "\xe2\x94\xa4", right_w, rdiv_t, rdiv_r);
			} else {
				fputs("\033[90m\xe2\x94\x82\033[0m ", stdout);
				print_clipped_padded(right_lines[i], right_w - 4);
				fputs(" \033[90m\xe2\x94\x82\033[0m", stdout);
			}
			putchar('\n');
		}

		print_border_line("\xe2\x94\x94", "\xe2\x94\x98", left_w, NULL, NULL);
		putchar(' ');
		print_border_line("\xe2\x94\x94", "\xe2\x94\x98", right_w, NULL, NULL);
		putchar('\n');

		/* Bottom full-width charts fill remaining vertical height (1 row safety margin) */
		int avail = rows - (1 + PANE_ROWS + 2) - 1;
		int data_rows = avail - 4;
		if (data_rows < 4)
			data_rows = 4;
		int tput_h = (data_rows * 60 + 50) / 100;
		if (tput_h < 3)
			tput_h = 3;
		int sig_h = data_rows - tput_h;
		if (sig_h < 1)
			sig_h = 1;

		render_throughput_box(h, cols, tput_h);
		render_signal_box(h, cols, sig_h);
	} else {
		/* Compact stacked layout for narrow (<100 col) terminals */
		char left_lines[PANE_ROWS][320], right_lines[PANE_ROWS][320];
		bool left_div[PANE_ROWS], right_div[PANE_ROWS];
		char ldiv_t[64], ldiv_r[64], rdiv_t[64], rdiv_r[64];

		build_left_pane(st, rf, cols - 4, left_lines, left_div, ldiv_t, ldiv_r);
		build_right_pane(st, rf, cnt, scans, scan_count, scan_pending, scan_elapsed,
			cols - 4, right_lines, right_div, rdiv_t, rdiv_r);

		print_border_line("\xe2\x94\x8c", "\xe2\x94\x90", cols,
			"\033[1;33mLink, Radio & RF Quality\033[0m", NULL);
		putchar('\n');
		int shown[] = {0, 2, 3, 4, 7, 8, 9, 10, 11};
		for (size_t k = 0; k < sizeof(shown) / sizeof(shown[0]); k++) {
			fputs("\033[90m\xe2\x94\x82\033[0m ", stdout);
			print_clipped_padded(left_lines[shown[k]], cols - 4);
			fputs(" \033[90m\xe2\x94\x82\033[0m\n", stdout);
		}
		for (int i = 0; i < 5; i++) {
			fputs("\033[90m\xe2\x94\x82\033[0m ", stdout);
			print_clipped_padded(right_lines[i], cols - 4);
			fputs(" \033[90m\xe2\x94\x82\033[0m\n", stdout);
		}
		print_border_line("\xe2\x94\x94", "\xe2\x94\x98", cols, NULL, NULL);
		putchar('\n');

		int avail = rows - 18 - 1;
		int tput_h = avail >= 10 ? 5 : 3;
		int sig_h = avail >= 12 ? 3 : 1;
		render_throughput_box(h, cols, tput_h);
		render_signal_box(h, cols, sig_h);
	}

	printf("\033[J");
	fflush(stdout);
}

static int run_scan_wait(void)
{
	struct wifi_status st;
	struct wifi_wpa_monitor mon;
	struct timespec start, now;

	wifi_get_status(&st);
	if (!st.has_wifi || !st.wpa_reachable)
		return 1;
	wifi_wpa_monitor_init(&mon);
	bool attached = wifi_wpa_monitor_open(&mon, st.iface);
	if (!wifi_trigger_scan(st.iface)) {
		wifi_wpa_monitor_close(&mon);
		return 1;
	}
	if (!attached || mon.fd < 0) {
		wifi_wpa_monitor_close(&mon);
		return 0;
	}

	clock_gettime(CLOCK_MONOTONIC, &start);
	while (running) {
		clock_gettime(CLOCK_MONOTONIC, &now);
		long elapsed_ms = (now.tv_sec - start.tv_sec) * 1000L +
			(now.tv_nsec - start.tv_nsec) / 1000000L;
		if (elapsed_ms >= 12000)
			break;
		struct pollfd pfd = {mon.fd, POLLIN, 0};
		int pr = poll(&pfd, 1, (int)(12000 - elapsed_ms));
		if (pr < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (pr == 0)
			break;
		unsigned int ev = wifi_wpa_monitor_drain(&mon);
		if (ev & (WIFI_EV_SCAN_RESULTS | WIFI_EV_SCAN_FAILED))
			break;
	}
	wifi_wpa_monitor_close(&mon);
	return 0;
}

int main(int argc, char **argv)
{
	bool once = (argc >= 2 && strcmp(argv[1], "--once") == 0);
	bool scan_wait = (argc >= 2 && strcmp(argv[1], "--scan-wait") == 0);
	struct termios orig, raw;
	bool interactive = false;
	bool focused = true;
	struct monitor_history hist = {0};
	struct wifi_scan_entry scans[WIFI_MAX_SCAN];
	size_t scan_count = 0;
	time_t last_scan_fetch = 0;
	time_t scan_trigger_time = 0;
	bool scan_pending = false;
	bool scan_results_ready = false;
	struct wifi_wpa_monitor wpa_mon;
	struct sigaction sa = {0};

	sa.sa_handler = handle_stop;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);

	if (scan_wait)
		return run_scan_wait();

	struct sigaction saw = {0};
	saw.sa_handler = handle_winch;
	sigemptyset(&saw.sa_mask);
	sigaction(SIGWINCH, &saw, NULL);

	wifi_wpa_monitor_init(&wpa_mon);

	if (!once && isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &orig) == 0) {
		raw = orig;
		raw.c_lflag &= ~(ICANON | ECHO);
		raw.c_cc[VMIN] = 1;
		raw.c_cc[VTIME] = 0;
		interactive = tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0;
	}

	if (interactive)
		printf("\033[H\033[2J\033[?25l\033[?1004h");
	else if (!once)
		printf("\033[H\033[2J\033[?25l");

	int rfkill_fd = once ? -1 : wifi_open_rfkill_fd();
	int netlink_fd = once ? -1 : wifi_open_netlink_fd();

	unsigned int esc_state = 0;
	while (running) {
		struct wifi_status st;
		struct rf_details rf = {0};
		struct wifi_net_counters cnt = {0};
		struct timespec now;

		bool did_resize = (resized != 0);
		resized = 0;
		/* Always sample lightweight throughput & signal every ~1s (even when
		 * unfocused) so temporal charts stay complete when switching back.
		 * Skip expensive iw forks, scan reads, and terminal redraws while hidden. */
		wifi_get_status(&st);
		clock_gettime(CLOCK_MONOTONIC, &now);

		if (focused) {
			collect_rf_details(&st, &rf);
			if (st.has_wifi && st.wpa_reachable) {
				if (!once && (wpa_mon.fd < 0 ||
						strcmp(wpa_mon.iface, st.iface) != 0 ||
						wifi_wpa_monitor_is_stale(&wpa_mon)))
					(void)wifi_wpa_monitor_open(&wpa_mon, st.iface);
				bool first_fetch = (last_scan_fetch == 0);
				bool scan_timed_out = scan_pending && (now.tv_sec - scan_trigger_time >= 15);
				bool periodic_due = !scan_pending && (now.tv_sec - last_scan_fetch >= SCAN_REFRESH_SEC);
				if (first_fetch || scan_results_ready || scan_timed_out || periodic_due) {
					scan_count = wifi_get_scan_results(st.iface, scans, WIFI_MAX_SCAN);
					last_scan_fetch = now.tv_sec;
					if (scan_results_ready || scan_timed_out) {
						scan_pending = false;
						scan_results_ready = false;
					}
					/* If cache expired down to <= 1 AP on startup, auto-scan once */
					if (first_fetch && !once && scan_count <= 1 && !scan_pending) {
						if (wifi_trigger_scan(st.iface)) {
							scan_pending = true;
							scan_trigger_time = now.tv_sec;
						}
					}
				}
			} else {
				wifi_wpa_monitor_close(&wpa_mon);
				scan_count = 0;
				scan_pending = false;
				scan_results_ready = false;
			}
		} else if (st.has_signal) {
			rf.signal_dbm = st.signal_dbm;
			rf.has_signal = true;
		}

		const char *active_if = st.has_wifi ? st.iface : st.eth_iface;
		if (active_if && *active_if && wifi_read_counters(active_if, &cnt)) {
			if (!hist.have_prev) {
				hist.prev = cnt;
				hist.prev_ts = now;
				hist.have_prev = true;
			} else {
				double dt = (double)(now.tv_sec - hist.prev_ts.tv_sec) +
					(double)(now.tv_nsec - hist.prev_ts.tv_nsec) / 1e9;
				if (dt >= 0.85) {
					double rx_bps = cnt.rx_bytes >= hist.prev.rx_bytes ?
						(double)(cnt.rx_bytes - hist.prev.rx_bytes) / dt : 0.0;
					double tx_bps = cnt.tx_bytes >= hist.prev.tx_bytes ?
						(double)(cnt.tx_bytes - hist.prev.tx_bytes) / dt : 0.0;
					history_push(&hist, rx_bps, tx_bps,
						rf.signal_dbm, rf.has_signal);
					hist.prev = cnt;
					hist.prev_ts = now;
				}
			}
		}

		if (focused) {
			if (did_resize && interactive)
				printf("\033[2J");
			long scan_elapsed = scan_pending ? (long)(now.tv_sec - scan_trigger_time) : 0;
			render_monitor(&st, &rf, &cnt, &hist, scans, scan_count,
				scan_pending, scan_elapsed);
			if (once)
				break;
		}

		struct pollfd fds[4];
		nfds_t nfds = 0;
		int idx_in = -1, idx_rfk = -1, idx_nl = -1, idx_wpa = -1;
		if (interactive) {
			idx_in = (int)nfds;
			fds[nfds].fd = STDIN_FILENO;
			fds[nfds].events = POLLIN;
			fds[nfds].revents = 0;
			nfds++;
		}
		if (rfkill_fd >= 0) {
			idx_rfk = (int)nfds;
			fds[nfds].fd = rfkill_fd;
			fds[nfds].events = POLLIN;
			fds[nfds].revents = 0;
			nfds++;
		}
		if (netlink_fd >= 0) {
			idx_nl = (int)nfds;
			fds[nfds].fd = netlink_fd;
			fds[nfds].events = POLLIN;
			fds[nfds].revents = 0;
			nfds++;
		}
		if (wpa_mon.fd >= 0) {
			idx_wpa = (int)nfds;
			fds[nfds].fd = wpa_mon.fd;
			fds[nfds].events = POLLIN;
			fds[nfds].revents = 0;
			nfds++;
		}
		int pr = poll(nfds ? fds : NULL, nfds, 1000);
		if (pr < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (idx_rfk >= 0 && (fds[idx_rfk].revents & POLLIN))
			(void)wifi_drain_rfkill_fd(rfkill_fd);
		if (idx_nl >= 0 && (fds[idx_nl].revents & POLLIN))
			(void)wifi_drain_netlink_fd(netlink_fd);
		if (idx_wpa >= 0 && (fds[idx_wpa].revents & (POLLIN | POLLERR | POLLHUP))) {
			unsigned int ev = wifi_wpa_monitor_drain(&wpa_mon);
			if ((ev & WIFI_EV_TERMINATING) || (fds[idx_wpa].revents & (POLLERR | POLLHUP))) {
				wifi_wpa_monitor_close(&wpa_mon);
				scan_pending = false;
			} else if (ev & WIFI_EV_SCAN_RESULTS) {
				scan_results_ready = true;
				scan_pending = false;
			} else if (ev & WIFI_EV_SCAN_FAILED) {
				scan_pending = false;
			} else if ((ev & WIFI_EV_SCAN_STARTED) && !scan_pending) {
				scan_pending = true;
				scan_trigger_time = now.tv_sec;
			}
		}
		if (idx_in >= 0 && pr > 0 && (fds[idx_in].revents & POLLIN)) {
			unsigned char buf[64];
			ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
			if (n <= 0)
				break;
			for (ssize_t i = 0; i < n; i++) {
				unsigned char c = buf[i];
				if (esc_state == 1) {
					esc_state = (c == '[') ? 2 : 0;
					continue;
				}
				if (esc_state == 2) {
					if (c == 'I')
						focused = true;
					else if (c == 'O')
						focused = false;
					esc_state = 0;
					continue;
				}
				if (c == '\033') {
					esc_state = 1;
				} else if (c == 'q' || c == 'Q') {
					running = 0;
					break;
				} else if (c == 'r' || c == 'R') {
					memset(&hist, 0, sizeof(hist));
				} else if (c == 's' || c == 'S') {
					if (st.has_wifi && st.wpa_reachable) {
						if (wpa_mon.fd < 0)
							(void)wifi_wpa_monitor_open(&wpa_mon, st.iface);
						if (wifi_trigger_scan(st.iface)) {
							scan_pending = true;
							scan_results_ready = false;
							scan_trigger_time = now.tv_sec;
						}
					}
				}
			}
		} else if (idx_in >= 0 && pr > 0 && (fds[idx_in].revents & (POLLERR | POLLHUP | POLLNVAL))) {
			break;
		}
	}

	wifi_wpa_monitor_close(&wpa_mon);
	if (rfkill_fd >= 0)
		close(rfkill_fd);
	if (netlink_fd >= 0)
		close(netlink_fd);

	if (interactive) {
		printf("\033[?1004l\033[?25h");
		tcsetattr(STDIN_FILENO, TCSANOW, &orig);
	} else if (!once) {
		printf("\033[?25h");
	}
	fflush(stdout);
	return 0;
}
