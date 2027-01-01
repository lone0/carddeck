#define _POSIX_C_SOURCE 200809L

#include "wifi_popup.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static time_t mono_sec(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
		return ts.tv_sec;
	return time(NULL);
}

static int utf8_display_cols(const char *s)
{
	int cols = 0;

	while (s && *s) {
		unsigned char c = (unsigned char)*s;
		uint32_t cp = c;
		size_t n = 1;
		if (c < 0x80) {
			n = 1;
		} else if ((c & 0xE0) == 0xC0 && s[1]) {
			cp = ((uint32_t)(c & 0x1F) << 6) | ((unsigned char)s[1] & 0x3F);
			n = 2;
		} else if ((c & 0xF0) == 0xE0 && s[1] && s[2]) {
			cp = ((uint32_t)(c & 0x0F) << 12) |
				(((uint32_t)(unsigned char)s[1] & 0x3F) << 6) |
				((unsigned char)s[2] & 0x3F);
			n = 3;
		} else if ((c & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
			cp = ((uint32_t)(c & 0x07) << 18) |
				(((uint32_t)(unsigned char)s[1] & 0x3F) << 12) |
				(((uint32_t)(unsigned char)s[2] & 0x3F) << 6) |
				((unsigned char)s[3] & 0x3F);
			n = 4;
		}
		if ((cp >= 0x1100 && cp <= 0x115F) ||
				(cp >= 0x2E80 && cp <= 0xA4CF) ||
				(cp >= 0xAC00 && cp <= 0xD7A3) ||
				(cp >= 0xF900 && cp <= 0xFAFF) ||
				(cp >= 0xFF00 && cp <= 0xFF60) ||
				cp >= 0x1F300)
			cols += 2;
		else
			cols += 1;
		s += n;
	}
	return cols;
}

void wifi_render_status_line(int row, int *wifi_col_start, int *wifi_col_end,
		int *mon_col_start, int *mon_col_end)
{
	struct wifi_status st;
	char net_line[160];
	char addr_line[192];
	const char *addr_color = "\033[0m";
	int col;

	wifi_get_status(&st);

	if (st.has_wifi) {
		if (st.rfkill_hard || st.rfkill_soft) {
			snprintf(net_line, sizeof(net_line), "WiFi off (%s rfkill)",
				st.rfkill_hard ? "hardware" : "software");
		} else if (st.connected) {
			const char *bars = wifi_signal_bars(st.signal_dbm, st.has_signal);
			snprintf(net_line, sizeof(net_line), "%s %.40s",
				bars, st.ssid[0] ? st.ssid : "connected");
		} else if (st.wpa_reachable) {
			snprintf(net_line, sizeof(net_line), "---- WiFi %s",
				st.state[0] ? st.state : "disconnected");
		} else {
			snprintf(net_line, sizeof(net_line), "---- WiFi (%s, wpa idle)", st.iface);
		}
	} else if (st.eth_iface[0]) {
		snprintf(net_line, sizeof(net_line), "Wired %s", st.eth_iface);
	} else {
		snprintf(net_line, sizeof(net_line), "offline");
	}

	/* Build full untruncated IPv4 / IPv6 address line for row + 1 */
	const char *v4 = NULL, *v6 = NULL, *fallback_if = NULL;
	if (st.has_wifi && (st.ipv4[0] || st.ipv6[0])) {
		v4 = st.ipv4[0] ? st.ipv4 : NULL;
		v6 = st.ipv6[0] ? st.ipv6 : NULL;
	} else if (st.eth_iface[0] && (st.eth_ipv4[0] || st.eth_ipv6[0])) {
		v4 = st.eth_ipv4[0] ? st.eth_ipv4 : NULL;
		v6 = st.eth_ipv6[0] ? st.eth_ipv6 : NULL;
		if (st.has_wifi)
			fallback_if = st.eth_iface;
	}
	if (v4 && v6) {
		if (fallback_if)
			snprintf(addr_line, sizeof(addr_line), "%s  |  %s (%s)", v4, v6, fallback_if);
		else
			snprintf(addr_line, sizeof(addr_line), "%s  |  %s", v4, v6);
	} else if (v4) {
		if (fallback_if)
			snprintf(addr_line, sizeof(addr_line), "%s (%s)", v4, fallback_if);
		else
			snprintf(addr_line, sizeof(addr_line), "%s", v4);
	} else if (v6) {
		if (fallback_if)
			snprintf(addr_line, sizeof(addr_line), "%s (%s)", v6, fallback_if);
		else
			snprintf(addr_line, sizeof(addr_line), "%s", v6);
	} else {
		snprintf(addr_line, sizeof(addr_line), "--");
		addr_color = "\033[90m";
	}

	col = 14 + utf8_display_cols(net_line) + 2;
	if (wifi_col_start)
		*wifi_col_start = col;
	if (wifi_col_end)
		*wifi_col_end = col + 7; /* "[w] WiFi" */
	if (mon_col_start)
		*mon_col_start = col + 10;
	if (mon_col_end)
		*mon_col_end = col + 20; /* "[m] Monitor" */

	const char *color = (st.has_wifi && st.connected) ? "\033[1;32m" :
		(st.has_wifi && (st.rfkill_hard || st.rfkill_soft)) ? "\033[1;31m" :
		(!st.has_wifi && (v4 || v6)) ? "\033[1;32m" : "\033[33m";

	printf("\033[%d;14H%s%s\033[0m  \033[1;36m[w] WiFi\033[0m  \033[1;35m[m] Monitor\033[0m\033[K"
		"\033[%d;14H%s%s\033[0m\033[K",
		row, color, net_line,
		row + 1, addr_color, addr_line);
}

static void clamp_cursor(struct wifi_popup *p)
{
	int total = (int)(p->saved_count + p->scan_count);

	if (total <= 0) {
		p->cursor = 0;
		p->saved_scroll = 0;
		p->scan_scroll = 0;
		return;
	}
	if (p->cursor < 0)
		p->cursor = 0;
	if (p->cursor >= total)
		p->cursor = total - 1;

	if (p->saved_count <= WIFI_POPUP_MAX_SAVED_VIS) {
		p->saved_scroll = 0;
	} else {
		size_t max_off = p->saved_count - WIFI_POPUP_MAX_SAVED_VIS;
		if (p->saved_scroll > max_off)
			p->saved_scroll = max_off;
		if (p->cursor < (int)p->saved_count) {
			size_t idx = (size_t)p->cursor;
			if (idx < p->saved_scroll)
				p->saved_scroll = idx;
			else if (idx >= p->saved_scroll + WIFI_POPUP_MAX_SAVED_VIS)
				p->saved_scroll = idx - WIFI_POPUP_MAX_SAVED_VIS + 1;
		}
	}

	if (p->scan_count <= WIFI_POPUP_MAX_SCAN_VIS) {
		p->scan_scroll = 0;
	} else {
		size_t max_off = p->scan_count - WIFI_POPUP_MAX_SCAN_VIS;
		if (p->scan_scroll > max_off)
			p->scan_scroll = max_off;
		if (p->cursor >= (int)p->saved_count) {
			size_t idx = (size_t)(p->cursor - (int)p->saved_count);
			if (idx < p->scan_scroll)
				p->scan_scroll = idx;
			else if (idx >= p->scan_scroll + WIFI_POPUP_MAX_SCAN_VIS)
				p->scan_scroll = idx - WIFI_POPUP_MAX_SCAN_VIS + 1;
		}
	}
}

void wifi_popup_refresh(struct wifi_popup *p)
{
	wifi_get_status(&p->status);
	if (p->status.has_wifi && p->status.wpa_reachable) {
		if (p->open && wifi_wpa_monitor_is_stale(&p->wpa_mon))
			(void)wifi_wpa_monitor_open(&p->wpa_mon, p->status.iface);
		p->saved_count = wifi_get_saved_networks(p->status.iface,
			p->saved, WIFI_MAX_SAVED);
		p->scan_count = wifi_get_scan_results(p->status.iface,
			p->scan, WIFI_MAX_SCAN);
		if (p->scanning && (mono_sec() - p->scan_started_at >= 15)) {
			p->scanning = false;
			snprintf(p->message, sizeof(p->message),
				"Scan complete (%zu nearby networks)", p->scan_count);
			p->message_is_err = false;
		}
	} else {
		p->saved_count = 0;
		p->scan_count = 0;
		p->scanning = false;
	}
	clamp_cursor(p);
}

void wifi_popup_close(struct wifi_popup *p)
{
	wifi_wpa_monitor_close(&p->wpa_mon);
	p->open = false;
	p->scanning = false;
}

void wifi_popup_open(struct wifi_popup *p)
{
	wifi_wpa_monitor_close(&p->wpa_mon);
	memset(p, 0, sizeof(*p));
	wifi_wpa_monitor_init(&p->wpa_mon);
	p->open = true;
	wifi_get_status(&p->status);
	if (p->status.has_wifi && p->status.wpa_reachable) {
		(void)wifi_wpa_monitor_open(&p->wpa_mon, p->status.iface);
		if (wifi_trigger_scan(p->status.iface)) {
			p->scanning = true;
			p->scan_started_at = mono_sec();
			snprintf(p->message, sizeof(p->message), "Scanning nearby networks...");
			p->message_is_err = false;
		}
	}
	wifi_popup_refresh(p);
}

void wifi_popup_handle_wpa_event(struct wifi_popup *p)
{
	unsigned int ev = wifi_wpa_monitor_drain(&p->wpa_mon);

	if (!ev || !p->open)
		return;
	if (ev & WIFI_EV_TERMINATING) {
		wifi_wpa_monitor_close(&p->wpa_mon);
		p->scanning = false;
	}
	if (ev & WIFI_EV_SCAN_RESULTS) {
		p->scanning = false;
		wifi_popup_refresh(p);
		snprintf(p->message, sizeof(p->message),
			"Scan complete (%zu nearby networks)", p->scan_count);
		p->message_is_err = false;
	} else if (ev & WIFI_EV_SCAN_FAILED) {
		p->scanning = false;
		snprintf(p->message, sizeof(p->message), "Scan failed (radio busy)");
		p->message_is_err = true;
	} else if (ev & WIFI_EV_AUTH_FAILED) {
		wifi_popup_refresh(p);
		snprintf(p->message, sizeof(p->message),
			"Authentication failed (check passphrase)");
		p->message_is_err = true;
	} else if (ev & WIFI_EV_STATE_CHANGED) {
		wifi_popup_refresh(p);
	}
	if (p->prompt == WIFI_PROMPT_NONE)
		wifi_popup_render(p);
}

void wifi_popup_render(struct wifi_popup *p)
{
	int row = 1;

	clamp_cursor(p);
	printf("\033[H\033[2J\033[?25l");
	printf("\033[1;36mCARD-DECK: WIFI PROFILES\033[0m"
		"          \033[90m[Esc/q] Back   [m] Live Monitor\033[0m\033[K\n\n");
	row += 2;

	/* Live status summary */
	if (!p->status.has_wifi) {
		printf("\033[33m  No wireless adapter detected.\033[0m");
		if (p->status.eth_iface[0])
			printf("  \033[90m(Wired: %s %s)\033[0m",
				p->status.eth_iface,
				p->status.eth_ipv4[0] ? p->status.eth_ipv4 : "no IP");
		printf("\033[K\n");
		row++;
	} else {
		const char *bars = wifi_signal_bars(p->status.signal_dbm, p->status.has_signal);
		const char *st_col = p->status.connected ? "\033[1;32m" : "\033[33m";
		printf("  Status : %s%s %s (%s)\033[0m  iface: %s",
			st_col, bars,
			p->status.ssid[0] ? p->status.ssid : "(none)",
			(p->status.rfkill_hard || p->status.rfkill_soft) ? "rfkill blocked" :
			(p->status.state[0] ? p->status.state : "disconnected"),
			p->status.iface);
		if (p->status.has_signal)
			printf("  %d dBm", p->status.signal_dbm);
		printf("\033[K\n");
		printf("  IP     : v4=%s   v6=%s\033[K\n",
			p->status.ipv4[0] ? p->status.ipv4 : "--",
			p->status.ipv6[0] ? p->status.ipv6 : "--");
		row += 2;
	}

	printf("\n");
	row++;

	/* Saved Networks */
	if (p->saved_count > WIFI_POPUP_MAX_SAVED_VIS) {
		size_t vis = p->saved_count - p->saved_scroll;
		if (vis > WIFI_POPUP_MAX_SAVED_VIS)
			vis = WIFI_POPUP_MAX_SAVED_VIS;
		printf("\033[1;33mSaved Networks\033[0m \033[90m(%zu-%zu/%zu)\033[0m  "
			"\033[90mEnter: connect  e: edit  d: forget  x: disconnect\033[0m\033[K\n",
			p->saved_scroll + 1, p->saved_scroll + vis, p->saved_count);
	} else {
		printf("\033[1;33mSaved Networks\033[0m  \033[90mEnter: connect  e: edit  d: forget  x: disconnect\033[0m\033[K\n");
	}
	row++;
	p->saved_first_row = row;
	if (p->saved_count == 0) {
		p->saved_vis = 0;
		printf("  \033[90m(no saved profiles)\033[0m\033[K\n");
		row++;
	} else {
		size_t vis = p->saved_count - p->saved_scroll;
		if (vis > WIFI_POPUP_MAX_SAVED_VIS)
			vis = WIFI_POPUP_MAX_SAVED_VIS;
		p->saved_vis = vis;
		for (size_t i = 0; i < vis; i++) {
			size_t idx = p->saved_scroll + i;
			bool sel = ((int)idx == p->cursor);
			const struct wifi_saved_net *n = &p->saved[idx];
			printf("%s  [%d] %c %-26.26s \033[90m%s prio=%d\033[0m\033[K\n",
				sel ? "\033[7m>" : " ",
				n->id,
				n->current ? '*' : ' ',
				n->ssid,
				n->current ? "connected" : (n->disabled ? "disabled" : "saved"),
				n->priority);
			row++;
		}
	}

	printf("\n");
	row++;

	/* Nearby Scanned Networks */
	if (p->scanning) {
		long elapsed = (long)(mono_sec() - p->scan_started_at);
		if (elapsed > 0)
			printf("\033[1;33mNearby Networks\033[0m  \033[33mScanning... (%lds)\033[0m  \033[90ma: add hidden/new  Enter: connect\033[0m\033[K\n", elapsed);
		else
			printf("\033[1;33mNearby Networks\033[0m  \033[33mScanning...\033[0m  \033[90ma: add hidden/new  Enter: connect\033[0m\033[K\n");
	} else if (p->scan_count > WIFI_POPUP_MAX_SCAN_VIS) {
		size_t vis = p->scan_count - p->scan_scroll;
		if (vis > WIFI_POPUP_MAX_SCAN_VIS)
			vis = WIFI_POPUP_MAX_SCAN_VIS;
		printf("\033[1;33mNearby Networks\033[0m \033[90m(%zu-%zu/%zu)\033[0m  "
			"\033[90ms: rescan  a: add hidden/new  Enter: connect\033[0m\033[K\n",
			p->scan_scroll + 1, p->scan_scroll + vis, p->scan_count);
	} else {
		printf("\033[1;33mNearby Networks\033[0m  \033[90ms: rescan  a: add hidden/new  Enter: connect\033[0m\033[K\n");
	}
	row++;
	p->scan_first_row = row;
	if (p->scan_count == 0) {
		p->scan_vis = 0;
		if (p->scanning)
			printf("  \033[33m(scanning nearby networks...)\033[0m\033[K\n");
		else
			printf("  \033[90m(no scan results — press s to scan, or a to add manually)\033[0m\033[K\n");
		row++;
	} else {
		size_t vis = p->scan_count - p->scan_scroll;
		if (vis > WIFI_POPUP_MAX_SCAN_VIS)
			vis = WIFI_POPUP_MAX_SCAN_VIS;
		p->scan_vis = vis;
		for (size_t i = 0; i < vis; i++) {
			size_t idx = p->scan_scroll + i;
			bool sel = ((int)(p->saved_count + idx) == p->cursor);
			const struct wifi_scan_entry *e = &p->scan[idx];
			printf("%s  %s %-24.24s %7s  %4d dBm  %-5s %s\033[0m\033[K\n",
				sel ? "\033[7m>" : " ",
				wifi_signal_bars(e->signal_dbm, true),
				e->ssid,
				wifi_freq_band(e->freq_mhz),
				e->signal_dbm,
				e->security,
				e->is_saved ? "[saved]" : "");
			row++;
		}
	}

	printf("\n");
	if (p->prompt != WIFI_PROMPT_NONE) {
		const char *label = "";
		bool masked = false;
		switch (p->prompt) {
		case WIFI_PROMPT_CONNECT_PSK:
			label = "Passphrase (Enter=connect, Esc=cancel)";
			masked = true;
			break;
		case WIFI_PROMPT_ADD_SSID:
			label = "New SSID (Enter=next, Esc=cancel)";
			break;
		case WIFI_PROMPT_ADD_PSK:
			label = "Passphrase (empty=open, Enter=connect)";
			masked = true;
			break;
		case WIFI_PROMPT_EDIT_SSID:
			label = "New SSID (empty=keep current)";
			break;
		case WIFI_PROMPT_EDIT_PSK:
			label = "New passphrase (empty=keep, -=open)";
			masked = true;
			break;
		case WIFI_PROMPT_EDIT_PRIO:
			label = "Priority integer (empty=keep current)";
			break;
		default:
			break;
		}
		printf("\033[1;36m  %s:\033[0m ", label);
		if (masked) {
			for (size_t i = 0; i < p->prompt_len; i++)
				putchar('*');
		} else {
			printf("%s", p->prompt_buf);
		}
		printf("\033[?25h\033[K\n");
	} else if (p->message[0]) {
		printf("  %s%s\033[0m\033[K\n",
			p->message_is_err ? "\033[1;31m" : "\033[1;32m",
			p->message);
	}
	printf("\033[J");
	fflush(stdout);
}

static void start_prompt(struct wifi_popup *p, enum wifi_popup_prompt kind)
{
	p->prompt = kind;
	p->prompt_buf[0] = '\0';
	p->prompt_len = 0;
}

static void activate_cursor_item(struct wifi_popup *p)
{
	char err[128] = "";

	if (!p->status.has_wifi || !p->status.wpa_reachable) {
		snprintf(p->message, sizeof(p->message), "wpa_supplicant not running");
		p->message_is_err = true;
		return;
	}
	if (p->cursor < (int)p->saved_count) {
		const struct wifi_saved_net *n = &p->saved[p->cursor];
		if (wifi_select_saved(p->status.iface, n->id)) {
			snprintf(p->message, sizeof(p->message), "Switching to saved network '%s'", n->ssid);
			p->message_is_err = false;
			wifi_popup_refresh(p);
		} else {
			snprintf(p->message, sizeof(p->message), "Failed to select network %d", n->id);
			p->message_is_err = true;
		}
		return;
	}
	int si = p->cursor - (int)p->saved_count;
	if (si >= 0 && si < (int)p->scan_count) {
		const struct wifi_scan_entry *e = &p->scan[si];
		if (e->is_saved && e->saved_id >= 0) {
			if (wifi_select_saved(p->status.iface, e->saved_id)) {
				snprintf(p->message, sizeof(p->message), "Switching to saved network '%s'", e->ssid);
				p->message_is_err = false;
				wifi_popup_refresh(p);
			} else {
				snprintf(p->message, sizeof(p->message), "Failed to select '%s'", e->ssid);
				p->message_is_err = true;
			}
			return;
		}
		if (strcmp(e->security, "OPEN") == 0) {
			if (wifi_connect_ssid(p->status.iface, e->ssid, "", err, sizeof(err))) {
				snprintf(p->message, sizeof(p->message), "Connected to open network '%s'", e->ssid);
				p->message_is_err = false;
				wifi_popup_refresh(p);
			} else {
				snprintf(p->message, sizeof(p->message), "%s", err[0] ? err : "connect failed");
				p->message_is_err = true;
			}
			return;
		}
		snprintf(p->pending_ssid, sizeof(p->pending_ssid), "%s", e->ssid);
		start_prompt(p, WIFI_PROMPT_CONNECT_PSK);
	}
}

static void submit_prompt(struct wifi_popup *p)
{
	char err[128] = "";
	enum wifi_popup_prompt kind = p->prompt;
	char input[128];

	snprintf(input, sizeof(input), "%s", p->prompt_buf);
	p->prompt = WIFI_PROMPT_NONE;
	p->prompt_buf[0] = '\0';
	p->prompt_len = 0;

	switch (kind) {
	case WIFI_PROMPT_CONNECT_PSK:
		if (wifi_connect_ssid(p->status.iface, p->pending_ssid, input, err, sizeof(err))) {
			snprintf(p->message, sizeof(p->message), "Saved & connecting to '%s'", p->pending_ssid);
			p->message_is_err = false;
			wifi_popup_refresh(p);
		} else {
			snprintf(p->message, sizeof(p->message), "%s", err[0] ? err : "connect failed");
			p->message_is_err = true;
		}
		break;
	case WIFI_PROMPT_ADD_SSID:
		if (!input[0]) {
			snprintf(p->message, sizeof(p->message), "Cancelled (empty SSID)");
			p->message_is_err = true;
			break;
		}
		snprintf(p->pending_ssid, sizeof(p->pending_ssid), "%s", input);
		start_prompt(p, WIFI_PROMPT_ADD_PSK);
		break;
	case WIFI_PROMPT_ADD_PSK:
		if (wifi_connect_ssid(p->status.iface, p->pending_ssid, input, err, sizeof(err))) {
			snprintf(p->message, sizeof(p->message), "Added & connecting to '%s'", p->pending_ssid);
			p->message_is_err = false;
			wifi_popup_refresh(p);
		} else {
			snprintf(p->message, sizeof(p->message), "%s", err[0] ? err : "add failed");
			p->message_is_err = true;
		}
		break;
	case WIFI_PROMPT_EDIT_SSID:
		snprintf(p->pending_ssid, sizeof(p->pending_ssid), "%s", input);
		start_prompt(p, WIFI_PROMPT_EDIT_PSK);
		break;
	case WIFI_PROMPT_EDIT_PSK:
		snprintf(p->pending_psk, sizeof(p->pending_psk), "%s", input);
		start_prompt(p, WIFI_PROMPT_EDIT_PRIO);
		break;
	case WIFI_PROMPT_EDIT_PRIO: {
		int prio = -1;
		if (input[0])
			prio = atoi(input);
		if (wifi_edit_saved(p->status.iface, p->pending_net_id,
				p->pending_ssid, p->pending_psk, prio, err, sizeof(err))) {
			snprintf(p->message, sizeof(p->message), "Updated profile [%d]", p->pending_net_id);
			p->message_is_err = false;
			wifi_popup_refresh(p);
		} else {
			snprintf(p->message, sizeof(p->message), "%s", err[0] ? err : "edit failed");
			p->message_is_err = true;
		}
		break;
	}
	default:
		break;
	}
}

enum wifi_popup_result wifi_popup_handle_byte(struct wifi_popup *p,
		unsigned char c, bool *focus_changed, bool *new_focused)
{
	if (focus_changed)
		*focus_changed = false;

	/* Escape sequence parser: handles FocusIn/Out, Up/Down arrows, SGR mouse */
	if (p->esc_state == 1) {
		if (c == '[') {
			p->esc_state = 2;
			p->esc_len = 0;
			return WIFI_POPUP_STAY;
		}
		p->esc_state = 0;
	} else if (p->esc_state == 2) {
		if (c == 'I') {
			p->esc_state = 0;
			if (focus_changed)
				*focus_changed = true;
			if (new_focused)
				*new_focused = true;
			wifi_popup_refresh(p);
			wifi_popup_render(p);
			return WIFI_POPUP_STAY;
		}
		if (c == 'O') {
			p->esc_state = 0;
			if (focus_changed)
				*focus_changed = true;
			if (new_focused)
				*new_focused = false;
			return WIFI_POPUP_STAY;
		}
		if (c == 'A') { /* Up arrow */
			p->esc_state = 0;
			if (p->prompt == WIFI_PROMPT_NONE) {
				p->cursor--;
				clamp_cursor(p);
				wifi_popup_render(p);
			}
			return WIFI_POPUP_STAY;
		}
		if (c == 'B') { /* Down arrow */
			p->esc_state = 0;
			if (p->prompt == WIFI_PROMPT_NONE) {
				p->cursor++;
				clamp_cursor(p);
				wifi_popup_render(p);
			}
			return WIFI_POPUP_STAY;
		}
		if (c == '<') {
			p->esc_state = 3;
			p->esc_len = 0;
			return WIFI_POPUP_STAY;
		}
		p->esc_state = 0;
		return WIFI_POPUP_STAY;
	} else if (p->esc_state == 3) {
		if (p->esc_len + 1 < sizeof(p->esc_buf))
			p->esc_buf[p->esc_len++] = (char)c;
		if (c == 'M' || c == 'm') {
			unsigned int btn, col, row;
			char kind;
			p->esc_buf[p->esc_len] = '\0';
			p->esc_state = 0;
			if (p->prompt == WIFI_PROMPT_NONE &&
					sscanf(p->esc_buf, "%u;%u;%u%c", &btn, &col, &row, &kind) == 4 &&
					btn == 0 && kind == 'M') {
				if ((int)row >= p->saved_first_row &&
						(int)row < p->saved_first_row + (int)p->saved_vis) {
					p->cursor = (int)(p->saved_scroll +
						(size_t)((int)row - p->saved_first_row));
					activate_cursor_item(p);
					wifi_popup_render(p);
				} else if ((int)row >= p->scan_first_row &&
						(int)row < p->scan_first_row + (int)p->scan_vis) {
					p->cursor = (int)p->saved_count +
						(int)(p->scan_scroll +
						(size_t)((int)row - p->scan_first_row));
					activate_cursor_item(p);
					wifi_popup_render(p);
				}
			}
			return WIFI_POPUP_STAY;
		}
		if ((c < '0' || c > '9') && c != ';')
			p->esc_state = 0;
		return WIFI_POPUP_STAY;
	}

	if (c == '\033') {
		/* Record timestamp so bare Esc only fires after WIFI_POPUP_ESC_TIMEOUT_MS */
		p->esc_state = 1;
		if (clock_gettime(CLOCK_MONOTONIC, &p->esc_started_at) != 0) {
			p->esc_started_at.tv_sec = 0;
			p->esc_started_at.tv_nsec = 0;
		}
		return WIFI_POPUP_STAY;
	}

	if (p->prompt != WIFI_PROMPT_NONE) {
		if (c == '\r' || c == '\n') {
			submit_prompt(p);
			wifi_popup_render(p);
		} else if (c == 0x7f || c == '\b') {
			if (p->prompt_len > 0)
				p->prompt_buf[--p->prompt_len] = '\0';
			wifi_popup_render(p);
		} else if (c == 0x03) { /* Ctrl+C cancels prompt */
			p->prompt = WIFI_PROMPT_NONE;
			snprintf(p->message, sizeof(p->message), "Cancelled");
			p->message_is_err = false;
			wifi_popup_render(p);
		} else if (c >= 0x20 && c != 0x7f && p->prompt_len + 1 < sizeof(p->prompt_buf)) {
			p->prompt_buf[p->prompt_len++] = (char)c;
			p->prompt_buf[p->prompt_len] = '\0';
			wifi_popup_render(p);
		}
		return WIFI_POPUP_STAY;
	}

	switch (c) {
	case 'q':
	case 'Q':
		wifi_popup_close(p);
		return WIFI_POPUP_CLOSED;
	case 'm':
	case 'M':
		wifi_popup_close(p);
		return WIFI_POPUP_OPEN_MONITOR;
	case 'j':
		p->cursor++;
		clamp_cursor(p);
		wifi_popup_render(p);
		break;
	case 'k':
		p->cursor--;
		clamp_cursor(p);
		wifi_popup_render(p);
		break;
	case '\r':
	case '\n':
		activate_cursor_item(p);
		wifi_popup_render(p);
		break;
	case 's':
	case 'S':
		if (p->status.has_wifi && p->status.wpa_reachable) {
			if (p->wpa_mon.fd < 0)
				(void)wifi_wpa_monitor_open(&p->wpa_mon, p->status.iface);
			if (wifi_trigger_scan(p->status.iface)) {
				p->scanning = true;
				p->scan_started_at = mono_sec();
				snprintf(p->message, sizeof(p->message), "Scanning nearby networks...");
				p->message_is_err = false;
			} else {
				snprintf(p->message, sizeof(p->message), "Scan request failed");
				p->message_is_err = true;
			}
		} else {
			snprintf(p->message, sizeof(p->message), "No active wireless interface");
			p->message_is_err = true;
		}
		wifi_popup_render(p);
		break;
	case 'a':
	case 'A':
		if (p->status.has_wifi && p->status.wpa_reachable) {
			p->pending_ssid[0] = '\0';
			start_prompt(p, WIFI_PROMPT_ADD_SSID);
		} else {
			snprintf(p->message, sizeof(p->message), "No active wireless interface");
			p->message_is_err = true;
		}
		wifi_popup_render(p);
		break;
	case 'e':
	case 'E':
		if (p->cursor < (int)p->saved_count) {
			p->pending_net_id = p->saved[p->cursor].id;
			p->pending_ssid[0] = '\0';
			p->pending_psk[0] = '\0';
			start_prompt(p, WIFI_PROMPT_EDIT_SSID);
		} else {
			snprintf(p->message, sizeof(p->message), "Select a saved network above to edit");
			p->message_is_err = true;
		}
		wifi_popup_render(p);
		break;
	case 'd':
	case 'D':
		if (p->cursor < (int)p->saved_count) {
			int id = p->saved[p->cursor].id;
			char name[128];
			snprintf(name, sizeof(name), "%s", p->saved[p->cursor].ssid);
			if (wifi_forget_saved(p->status.iface, id)) {
				snprintf(p->message, sizeof(p->message), "Forgot saved network '%s'", name);
				p->message_is_err = false;
				wifi_popup_refresh(p);
			} else {
				snprintf(p->message, sizeof(p->message), "Failed to forget '%s'", name);
				p->message_is_err = true;
			}
		} else {
			snprintf(p->message, sizeof(p->message), "Select a saved network above to forget");
			p->message_is_err = true;
		}
		wifi_popup_render(p);
		break;
	case 'x':
	case 'X':
		if (p->status.has_wifi && wifi_disconnect(p->status.iface)) {
			snprintf(p->message, sizeof(p->message), "Disconnected");
			p->message_is_err = false;
			wifi_popup_refresh(p);
		} else {
			snprintf(p->message, sizeof(p->message), "Disconnect failed");
			p->message_is_err = true;
		}
		wifi_popup_render(p);
		break;
	default:
		break;
	}
	return WIFI_POPUP_STAY;
}

long wifi_popup_escape_remaining_ms(const struct wifi_popup *p)
{
	struct timespec now;
	long elapsed;

	if (!p || !p->open || p->esc_state != 1)
		return -1;
	if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
		return 0;
	elapsed = (now.tv_sec - p->esc_started_at.tv_sec) * 1000L +
		(now.tv_nsec - p->esc_started_at.tv_nsec) / 1000000L;
	if (elapsed < 0)
		return 0;
	if (elapsed >= WIFI_POPUP_ESC_TIMEOUT_MS)
		return 0;
	return WIFI_POPUP_ESC_TIMEOUT_MS - elapsed;
}

enum wifi_popup_result wifi_popup_flush_escape(struct wifi_popup *p)
{
	if (p->esc_state != 1)
		return WIFI_POPUP_STAY;
	p->esc_state = 0;
	if (p->prompt != WIFI_PROMPT_NONE) {
		p->prompt = WIFI_PROMPT_NONE;
		p->prompt_buf[0] = '\0';
		p->prompt_len = 0;
		snprintf(p->message, sizeof(p->message), "Cancelled");
		p->message_is_err = false;
		wifi_popup_render(p);
		return WIFI_POPUP_STAY;
	}
	wifi_popup_close(p);
	return WIFI_POPUP_CLOSED;
}
