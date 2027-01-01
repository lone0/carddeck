# WiFi Management & Live RF Monitor

CardDeck splits WiFi into two complementary interfaces backed by
`wpa_supplicant` (`/var/lib/carddeck/wpa_supplicant.conf`, mode `0600`) and
`dhcpcd`:

## 1. Everyday Inline WiFi Widget (inside `CardDeck-Launcher`)

- **Live status line (`Network :` on Slot 0):** Displays signal bars, SSID,
  connection state, and IPv4/IPv6 addresses while `CardDeck-Launcher` is
  visible, reacting immediately to kernel `/dev/rfkill` and `NETLINK_ROUTE`
  (link/IP) events while pausing completely with zero polling when hidden.
- **Ephemeral profile pop-up (`[w] WiFi` or press `w`):**
  - **Choose** a saved profile (`Enter` or click) to reconnect immediately.
  - **Scan & connect** (`s` to rescan, `Enter` on any nearby network, masked
    passphrase prompt for secured networks).
  - **Add** a hidden/new SSID (`a`).
  - **Edit** a saved profile's SSID, passphrase, or priority (`e`).
  - **Forget** a saved profile (`d`) or **disconnect** (`x`).
  - Press `Esc` or `q` to dismiss back to the launcher dashboard.

## 2. Long-Lived Professional WiFi Monitor Card (`carddeck-wifi`)

Open from `[m] Monitor` (or press `m` on Slot 0, or `carddeck wifi monitor`):

- **Link, RF & Neighbor diagnostics:** Responsive full-screen layout with
  side-by-side framed panes (`Link & Radio PHY` on the left; `Signal Quality,
  Error Statistics & Nearby APs` with co-channel count and `[s]` rescan on the
  right), covering SSID/BSSID, driver, auth/cipher, IPv4/IPv6, radio generation
  (`802.11a/b/g`, Wi-Fi 4 HT, Wi-Fi 5 VHT, Wi-Fi 6/6E HE, Wi-Fi 7 EHT), band,
  channel & width (up to 320 MHz), TX/RX PHY bitrates (MCS/NSS/GI, Wi-Fi 7 MLO
  links), signal/noise/SNR, TX retry & failure rates, RX drops, beacon loss,
  and NIC byte/packet/error counters.
- **Live full-width temporal charts:** Multi-row RX/TX throughput bar chart
  (current, avg, peak) and auto-scaled multi-row signal dBm history graph
  spanning the full terminal width (up to 300 s history, e.g. 112 s on
  1024×600 YeeLoong, dynamically reflowing on `SIGWINCH`). While unfocused
  (DECSET 1004), terminal redraws, `iw` queries, and scan reads pause while
  lightweight 1 s sysfs/signal sampling continues in the background so the full
  history is ready immediately when you switch back.

## CLI & Agent Commands

```sh
carddeck wifi status [--json]
carddeck wifi scan [--json]
carddeck wifi saved [--json]
carddeck wifi connect <ssid> [passphrase]
carddeck wifi edit <id> [--ssid <ssid>] [--psk <psk|->] [--priority <n>]
carddeck wifi forget <id>
carddeck wifi disconnect
carddeck wifi monitor
```
