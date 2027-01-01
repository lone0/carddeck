#ifndef CARDDECK_WIFI_CTL_H
#define CARDDECK_WIFI_CTL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WIFI_MAX_SCAN 32
#define WIFI_MAX_SAVED 32

struct wifi_status {
	bool has_wifi;
	char iface[32];
	bool rfkill_soft;
	bool rfkill_hard;
	bool wpa_reachable;
	bool connected;
	char state[32];
	char ssid[128];
	char bssid[32];
	int freq_mhz;
	int signal_dbm;
	int noise_dbm;
	bool has_signal;
	bool has_noise;
	char key_mgmt[48];
	char pairwise_cipher[32];
	char ipv4[48];
	char ipv6[64];
	char eth_iface[32];
	char eth_ipv4[48];
	char eth_ipv6[64];
};

struct wifi_scan_entry {
	char bssid[32];
	char ssid[128];
	int freq_mhz;
	int signal_dbm;
	char security[20];
	char flags[128];
	bool is_saved;
	int saved_id;
};

struct wifi_saved_net {
	int id;
	char ssid[128];
	char bssid[32];
	char flags[64];
	bool current;
	bool disabled;
	int priority;
};

struct wifi_net_counters {
	uint64_t rx_bytes;
	uint64_t tx_bytes;
	uint64_t rx_packets;
	uint64_t tx_packets;
	uint64_t rx_errors;
	uint64_t tx_errors;
	uint64_t rx_dropped;
	uint64_t tx_dropped;
	bool valid;
};

/* Inspect wireless/wired interfaces, rfkill, IPv4/IPv6, and wpa_supplicant status */
void wifi_get_status(struct wifi_status *out);

/* Read /sys/class/net/<iface>/statistics counters */
bool wifi_read_counters(const char *iface, struct wifi_net_counters *out);

/* Trigger wpa_supplicant SCAN */
bool wifi_trigger_scan(const char *iface);

/* Fetch deduplicated, signal-sorted scan results (cross-referenced with saved networks) */
size_t wifi_get_scan_results(const char *iface, struct wifi_scan_entry *out, size_t max_out);

/* Fetch saved networks from wpa_supplicant LIST_NETWORKS */
size_t wifi_get_saved_networks(const char *iface, struct wifi_saved_net *out, size_t max_out);

/* Connect to a new or existing SSID (empty psk = open network); persists via SAVE_CONFIG */
bool wifi_connect_ssid(const char *iface, const char *ssid, const char *psk,
		char *err_buf, size_t err_size);

/* Switch to an already-saved network ID and persist */
bool wifi_select_saved(const char *iface, int net_id);

/* Edit a saved network's SSID, passphrase ("-" clears PSK to open), or priority (>=0) */
bool wifi_edit_saved(const char *iface, int net_id, const char *new_ssid,
		const char *new_psk, int new_priority, char *err_buf, size_t err_size);

/* Forget (remove) a saved network ID and persist */
bool wifi_forget_saved(const char *iface, int net_id);

/* Disconnect active WiFi association */
bool wifi_disconnect(const char *iface);

/* Format a compact signal strength indicator and band label */
const char *wifi_signal_bars(int dbm, bool has_signal);
const char *wifi_freq_band(int freq_mhz);
int wifi_freq_to_channel(int freq_mhz);

/* Event-driven kernel & wpa_supplicant monitors (mainline /dev/rfkill, NETLINK_ROUTE, wpa ATTACH) */
int wifi_open_rfkill_fd(void);
bool wifi_drain_rfkill_fd(int fd);
int wifi_open_netlink_fd(void);
bool wifi_drain_netlink_fd(int fd);

#define WIFI_EV_SCAN_STARTED   (1u << 0)
#define WIFI_EV_SCAN_RESULTS   (1u << 1)
#define WIFI_EV_SCAN_FAILED    (1u << 2)
#define WIFI_EV_STATE_CHANGED  (1u << 3)
#define WIFI_EV_TERMINATING    (1u << 4)
#define WIFI_EV_AUTH_FAILED    (1u << 5)

struct wifi_wpa_monitor {
	int fd;
	char local_path[256];
	char dest_path[256];
	char iface[32];
	uint64_t dest_dev;
	uint64_t dest_ino;
	int64_t dest_ctime_sec;
	int64_t dest_ctime_nsec;
};

void wifi_wpa_monitor_init(struct wifi_wpa_monitor *m);
bool wifi_wpa_monitor_open(struct wifi_wpa_monitor *m, const char *iface);
bool wifi_wpa_monitor_is_stale(const struct wifi_wpa_monitor *m);
unsigned int wifi_wpa_monitor_drain(struct wifi_wpa_monitor *m);
void wifi_wpa_monitor_close(struct wifi_wpa_monitor *m);

#endif
