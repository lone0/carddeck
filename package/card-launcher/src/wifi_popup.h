#ifndef CARDDECK_WIFI_POPUP_H
#define CARDDECK_WIFI_POPUP_H

#include "wifi_ctl.h"
#include <stdbool.h>
#include <stddef.h>
#include <time.h>

enum wifi_popup_prompt {
	WIFI_PROMPT_NONE = 0,
	WIFI_PROMPT_CONNECT_PSK,
	WIFI_PROMPT_ADD_SSID,
	WIFI_PROMPT_ADD_PSK,
	WIFI_PROMPT_EDIT_SSID,
	WIFI_PROMPT_EDIT_PSK,
	WIFI_PROMPT_EDIT_PRIO,
};

enum wifi_popup_result {
	WIFI_POPUP_STAY = 0,
	WIFI_POPUP_CLOSED,
	WIFI_POPUP_OPEN_MONITOR,
};

#define WIFI_POPUP_MAX_SAVED_VIS 8
#define WIFI_POPUP_MAX_SCAN_VIS 10
#define WIFI_POPUP_ESC_TIMEOUT_MS 350

struct wifi_popup {
	bool open;
	struct wifi_status status;
	struct wifi_saved_net saved[WIFI_MAX_SAVED];
	size_t saved_count;
	struct wifi_scan_entry scan[WIFI_MAX_SCAN];
	size_t scan_count;
	int cursor; /* 0..saved_count-1 = saved, saved_count..total-1 = scan */
	size_t saved_scroll;
	size_t scan_scroll;
	size_t saved_cap;
	size_t scan_cap;
	size_t saved_vis;
	size_t scan_vis;
	int term_rows;
	int term_cols;
	int saved_first_row;
	int scan_first_row;
	enum wifi_popup_prompt prompt;
	char prompt_buf[128];
	size_t prompt_len;
	char pending_ssid[128];
	char pending_psk[128];
	int pending_net_id;
	char message[160];
	bool message_is_err;
	struct wifi_wpa_monitor wpa_mon;
	bool scanning;
	time_t scan_started_at;
	/* Minimal escape parser for arrow keys and SGR mouse inside popup */
	unsigned int esc_state;
	struct timespec esc_started_at;
	char esc_buf[48];
	size_t esc_len;
};

/* Render the two-line Network (row) + full IPv4/IPv6 Address (row + 1) status block */
void wifi_render_status_line(int row, int *wifi_col_start, int *wifi_col_end,
		int *mon_col_start, int *mon_col_end);

/* Open/close the inline WiFi profile manager pop-up and wpa_supplicant event monitor */
void wifi_popup_open(struct wifi_popup *p);
void wifi_popup_close(struct wifi_popup *p);

/* Handle asynchronous wpa_supplicant events (CTRL-EVENT-SCAN-RESULTS, state changes) */
void wifi_popup_handle_wpa_event(struct wifi_popup *p);

/* Refresh status, saved networks, and scan results */
void wifi_popup_refresh(struct wifi_popup *p);

/* Render the inline WiFi pop-up full screen */
void wifi_popup_render(struct wifi_popup *p);

/* Feed one input byte while pop-up is open */
enum wifi_popup_result wifi_popup_handle_byte(struct wifi_popup *p,
		unsigned char c, bool *focus_changed, bool *new_focused);

/* Remaining ms until a pending bare Esc flushes, or -1 if none pending */
long wifi_popup_escape_remaining_ms(const struct wifi_popup *p);

/* Flush a bare Esc keypress (after escape timeout expires) */
enum wifi_popup_result wifi_popup_flush_escape(struct wifi_popup *p);

#endif
