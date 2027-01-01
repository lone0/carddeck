# 03 — Agent Playbook: Wi-Fi and Networking (`WIFI-01` .. `WIFI-05`)

**Prerequisites:** Complete `00-setup-and-primitives.md` (GUI env vars exported,
backup `$BACKUP` saved, screenshot primitive ready). If the target has no
wireless NIC (`[ ! -d /sys/class/net/*/wireless ]`), verify wired fallback in
`WIFI-01` and `S40wpa_supplicant` silent exit in `WIFI-02`, and mark
wireless-only steps `BLOCKED (wired-only hardware)`.

---

## `WIFI-01` — Launcher Two-Line Network + Full IPv6 Status (Screenshot Analysis)

**Goal:** Verify Row 10 (`Network`) and Row 11 (`Address`) on
`CardDeck-Launcher` show crisp signal bars, SSID, `[w] WiFi` / `[m] Monitor`,
and **full untruncated IPv4 and IPv6** (even when `rtl8187` reports positive
saturated `RSSI` alongside `AVG_BEACON_RSSI`).

**Steps:**
1. Record the target's exact active IPv4 and IPv6 addresses over SSH:
   ```sh
   carddeck wifi status --json
   ip -o addr show dev "$WIFI_IFACE"
   wpa_cli -i "$WIFI_IFACE" signal_poll
   ```
2. Focus Slot `0` (`CardDeck-Launcher`), wait 3 s so OSD clears, capture
   `wifi01-launcher.png` (Primitive A), and inspect with your vision tool:
   - **Check 1 (Row 10 `Network`):** Shows solid green Unicode signal bars
     (`▂▄▆█`, **NOT** `----` when connected!), the exact connected SSID, and
     clickable cyan `[w] WiFi` and magenta `[m] Monitor` labels with clean
     spacing.
   - **Check 2 (Row 11 `Address`):** Shows the full IPv4 address AND the
     **complete, untruncated IPv6 address** (all characters matching `ip addr`,
     no `...` ellipsis, no line wrap).
   - **Check 3 (Alignment):** `Network  :` and `Address  :`
     colons line up vertically with `Hardware :` .. `Time     :`.
3. *(Wired-only target check)* Verify `Network : Wired <iface>` and Row 11
   `Address :` shows full wired IPv4/IPv6.

**PASS:** Checks 1, 2, and 3 pass on visual inspection.

---

## `WIFI-02` — Inline `[w] WiFi` Pop-up UI, Error Handling & `S40wpa_supplicant` Persistence

**Goal:** Verify interactive `[w] WiFi` UI rendering (`CARD-DECK: WIFI
PROFILES`), masked passphrase input, invalid `< 8`-char PSK rejection,
non-disruptive profile CRUD, and `S40wpa_supplicant` `0600` config persistence
/ migration.

**Safety note:** If your SSH connection runs over `$WIFI_IFACE`, do **NOT**
forget or disconnect the currently active SSID! Test add/edit/forget on a
**harmless dummy profile** (low priority, non-selected) instead.

**Steps:**
1. Verify `wpa_supplicant` process, config migration headers, and `0600`
   permissions:
   ```sh
   ps w | grep '[w]pa_supplicant'
   ls -la /var/lib/carddeck/wpa_supplicant.conf
   grep -E 'ctrl_interface|update_config' /var/lib/carddeck/wpa_supplicant.conf
   ```
   - **Check 1:** `wpa_supplicant` is running with
     `-c /var/lib/carddeck/wpa_supplicant.conf`; file mode is `-rw-------`
     (`0600`) and contains both `ctrl_interface=` and `update_config=1`.
2. **Interactive `[w] WiFi` pop-up visual & key check:**
   Launch an isolated `card-launcher` PTY (or focus Slot `0` and inject `w`),
   capture `wifi02-popup.png` (Primitive A), then send `a` + dummy SSID +
   short passphrase (`123`) to inspect masked `***` rendering and rejection,
   then press `Esc` / `q` to dismiss:
   - **Check 2:** `CARD-DECK: WIFI PROFILES` shows live Status, IPv4/IPv6,
     `Saved Networks`, and `Nearby Networks`; passphrase prompt masks typed
     characters as `*` (never cleartext); `< 8`-char PSK is rejected cleanly
     with a red error message without crashing; `Esc`/`q` returns cleanly to
     `CardDeck-Launcher`.
3. Exercise non-disruptive profile CRUD + Unicode SSID round-trip via CLI:
   ```sh
   NID=$(wpa_cli -i "$WIFI_IFACE" add_network | tail -n 1)
   carddeck wifi edit "$NID" --ssid "CardDeck-TestDummy" --psk "testpass1234" --priority 1
   carddeck wifi saved --json
   grep -q "CardDeck-TestDummy" /var/lib/carddeck/wpa_supplicant.conf && echo "PERSISTED_OK"
   carddeck wifi forget "$NID"
   grep -q "CardDeck-TestDummy" /var/lib/carddeck/wpa_supplicant.conf && echo "STILL_PRESENT!" || echo "FORGOTTEN_OK"
   ```
   - **Check 3:** `PERSISTED_OK` then `FORGOTTEN_OK` printed; active connection
     remained uninterrupted; `wpa_supplicant.conf` stays mode `0600`.
4. *(Only when SSH is over wired Ethernet!)* Restart `S40wpa_supplicant`
   (`/etc/init.d/S40wpa_supplicant restart`) while `carddeck-wifi` is running:
   - **Check 4:** `carddeck-wifi` survives `CTRL-EVENT-TERMINATING` and
     automatically re-attaches once `wpa_supplicant` restarts (`[s]` scan still
     receives `CTRL-EVENT-SCAN-RESULTS`).

**PASS:** Checks 1, 2, 3 (and 4 when wired SSH is available) succeed.

---

## `WIFI-03` — Asynchronous Scan Events (`ATTACH` / `CTRL-EVENT-SCAN-RESULTS`) on Slow Radios

**Goal:** Prove that after `wpa_supplicant`'s 180 s BSS cache expires (down to
just the 1 connected AP), scanning waits for `CTRL-EVENT-SCAN-RESULTS` across
slow multi-second sweeps (~7–8 s on USB `rtl8187`) and populates all nearby APs
immediately upon completion.

**Steps:**
1. **CLI scan test (`carddeck wifi scan` → `carddeck-wifi --scan-wait`):**
   ```sh
   wpa_cli -i "$WIFI_IFACE" bss_flush 0
   BEFORE_N=$(wpa_cli -i "$WIFI_IFACE" scan_results | tail -n +2 | wc -l)
   T0=$(date +%s)
   AFTER_N=$(XDG_RUNTIME_DIR=/run/user/0 carddeck wifi scan | wc -l)
   T1=$(date +%s)
   echo "before=$BEFORE_N after=$AFTER_N elapsed=$((T1 - T0))s"
   ```
   - **Check 1:** `before` is `1` (connected AP only); `carddeck wifi scan`
     waits until hardware scan completes (e.g. `~7–9 s` on `rtl8187`, `< 2 s`
     on modern PCIe Wi-Fi) and returns `after > 1` APs (assuming >1 AP in RF
     range).
2. **Interactive `carddeck-wifi` startup auto-scan & `[s]` key test:**
   Run an interactive PTY session over SSH (`ssh -tt`) right after
   `wpa_cli -i "$WIFI_IFACE" bss_flush 0`, launching
   `COLUMNS=127 LINES=37 XDG_RUNTIME_DIR=/run/user/0 carddeck-wifi` for ~12 s
   and then sending `q`:
   - **Check 2:** Output shows `Scanning...` → `Scanning... (1s)` .. `(Ns)`
     continuously while the radio sweeps (does **NOT** clear at 2 s!), and the
     instant `CTRL-EVENT-SCAN-RESULTS` fires it transitions directly to
     `<N> APs  ch <C>: <K>` with multiple nearby SSIDs populated!

**PASS:** Checks 1 and 2 succeed.

---

## `WIFI-04` — Full-Screen `carddeck-wifi` RF Monitor (Screenshot Analysis & Focus Pause)

**Goal:** Verify full-screen edge-to-edge layout, zero right-edge clipping,
live throughput/signal charts, Nearby APs + co-channel highlight, and
unfocused `iw`/redraw suppression while preserving 1 s background sampling.

**Steps:**
1. Open and focus `CardDeck-WiFi`:
   ```sh
   carddeck wifi monitor
   sleep 2
   ```
   Focus the `CardDeck-WiFi` slot (Primitive B).
2. Generate light varied traffic over `$WIFI_IFACE` for ~20 s so both charts
   populate:
   ```sh
   GW=$(ip route show dev "$WIFI_IFACE" | awk '/default/{print $3; exit}')
   for i in 1 2 3 4 5; do
     ping -I "$WIFI_IFACE" -c 4 -i 0.25 -s 1400 "${GW:-192.168.1.1}" >/dev/null 2>&1 || true
     sleep 3
   done
   sleep 4
   ```
3. Capture `wifi04-monitor.png` (Primitive A) and inspect with your vision tool:
   - **Check 1 (Full screen, zero wasted pane):** Layout spans 100% of screen
     width and height with **two balanced side-by-side framed panes** on top
     (`Link & Identity` / `Radio & PHY Negotiation` left; `Signal Quality &
     Error Statistics` / `Nearby APs` right) and **two full-width framed chart
     boxes** below (`Throughput History` + `Signal History`).
   - **Check 2 (Zero right-edge clipping):** Header ends with intact `[q] Close`
     (NOT `[q] Clos`), and EVERY box right border (`┐`, `│`, `┤`, `┘`) is
     completely visible and aligned vertically down the right edge.
   - **Check 3 (Rich data & charts):**
     - Full untruncated IPv4 & IPv6, radio generation, channel/width, TX/RX
       rates, signal bars + dBm (not `--`), color-coded TX retries/fails, NIC
       RX/TX byte totals, and Nearby APs list with `*` on current SSID and
       co-channel count (`ch <C>: <K>`).
     - `Throughput History` shows multi-row cyan RX / magenta TX bars with peak
       & half-peak Y-axis labels and clean `-Ns ... -60s ... -30s ... now`
       bottom axis (real minus signs, not box dashes).
     - `Signal History` shows multi-row auto-scaled dBm bars with `[min..max
       dBm]` range.
4. **Chart reset & unfocused behavior check:**
   - Press `r` inside `CardDeck-WiFi` (or run an interactive PTY) and confirm
     `Throughput History` peak and bars clear cleanly back to `1.0 KiB/s`.
   - Switch focus away to Slot `0` for 5 s, verify `carddeck-wifi` stops
     spawning `iw` forks, generate a 10-packet ping burst while hidden, switch
     back to `CardDeck-WiFi`, and capture `wifi04-resumed.png`:
   - **Check 4:** Chart reset works cleanly, and the throughput burst from
     while `CardDeck-WiFi` was hidden appears intact on the right edge of
     `Throughput History` (proving 1 s background sampling continued while
     redraws & `iw` forks paused).

**PASS:** Checks 1, 2, 3, and 4 pass.

---

## `WIFI-05` — Kernel RF/Network Event Monitors & CLI JSON Matrix

**Goal:** Verify `card-launcher` and `carddeck-wifi` hold live `/dev/rfkill`
and `NETLINK_ROUTE` fds, react immediately to software rfkill (only if SSH is
over wired Ethernet!), and expose complete `carddeck wifi` CLI & skill docs.

**Steps:**
1. Verify live kernel event fds on running processes:
   ```sh
   LPID=$(pidof card-launcher)
   WPID=$(pidof carddeck-wifi | awk '{print $1}')
   ls -la /proc/$LPID/fd /proc/$WPID/fd
   ```
   - **Check 1:** Both `card-launcher` and `carddeck-wifi` hold open fds to
     `/dev/rfkill` and netlink/unix sockets (`socket:[...]`).
2. *(Only when SSH is connected over a wired NIC, NOT `$WIFI_IFACE`!)* Run
   `rfkill block wifi` while Slot `0` is focused, wait 0.5 s, capture
   `wifi05-rfkill-off.png`, then run `rfkill unblock wifi`:
   - **Check 2:** `wifi05-rfkill-off.png` immediately displays red
     `WiFi off (software rfkill)` on Row 11 without waiting for the 2 s timer.
   *(For physical hardware rfkill switch testing, see `06-physical-human-guided.md`
   `PHYS-06`.)*
3. Exercise `carddeck wifi` CLI JSON commands and skill doc:
   ```sh
   carddeck wifi status --json
   carddeck wifi saved --json
   carddeck wifi scan --json
   test -r /usr/share/carddeck/skill/wifi.md && grep -q 'WiFi' /root/.agents/skills/carddeck/SKILL.md && echo "SKILL_OK"
   ```
   - **Check 3:** All `--json` outputs parse as valid JSON (`iface`, `ssid`,
     `signal_dbm`, `ipv4`, `ipv6`) and `SKILL_OK` prints.

**PASS:** Checks 1, 2 (when wired SSH available), and 3 succeed.
