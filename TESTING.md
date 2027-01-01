# CardDeck regression test plan

This plan translates `DESIGN.md` into behavioral regression cases for **common
CardDeck behavior** and **real physical machines** (e.g., Lemote YeeLoong 8089
on X11 and real x86-64 hardware on Wayland). A case is not considered passed
merely because it appears here or because its components build. Record the
revision, image version, target, execution method, result, and any limitations
when reporting a run.

## Execution modes and agent automation

Most cases in this plan can be executed autonomously by an AI agent without
manual clicking:

- **Host unit (`Host`):** Fast deterministic tests run via `unittest` on a
  Linux host (mocked WM/`wpa_supplicant`/`iw`/PTY).
  ```sh
  python3 -m unittest discover -s package/card-launcher/tests -v
  ```
- **Agent CLI/SSH orchestration (`Agent-CLI`):** Automated end-to-end on a
  running target over remote SSH using `/usr/bin/carddeck` (`info`, `cards`,
  `defs`, `shortcuts`, `wifi`, `im`, `reload`, `docs` — with `--json`),
  `/usr/bin/carddeck-wm`, WM IPC (`ratpoison -c` / `swaymsg`), `/proc`, and
  `sysfs`.
- **Agent visual screenshot analysis (`Agent-Visual`):** Automated on a live
  graphical session by triggering states via CLI/WM/input injection, capturing
  lossless screenshots (e.g., X11 `XGetImage` → PNG or Wayland `grim` → PNG),
  and inspecting the rendered pixels with a vision-capable agent (verifying
  layout, borders, truncation, CJK bitmap crispness, OSD visibility/timing, and
  charts).
- **Agent remote hardware check (`Agent-HW`):** Automated over remote SSH on
  the physical target by inspecting `dmesg`, `/proc/cpuinfo`, `/proc/interrupts`,
  `cpufreq`, `clocksource`, `Xorg.0.0.log`, `wpa_cli`/`iw`, ALSA, power-supply
  `sysfs`, and running on-device C workload tests (`package/mips64r1-emu/tests/`).
- **Physical human-in-the-loop (`Human+Agent`):** Only physical actions an
  agent cannot perform remotely (toggling a physical hardware rfkill slider,
  unplugging AC power, listening to physical speaker output, pressing physical
  laptop keys). Even here, the agent monitors kernel/UI state live over SSH to
  confirm the reaction.

Always back up user data before flashing a real machine, verify image SHA-256
before extraction, and preserve user data partitions (`/var/lib/carddeck`,
`/root`, `/home`) across rootfs updates.

## Agent-executable test scripts

Self-contained playbooks under `tests/agent-scripts/` allow a fresh AI agent
with zero prior CardDeck context to execute every remote test case and guide a
human through physical-world checks step by step:

| Script | Scope | Mode |
|---|---|---|
| [`tests/agent-scripts/00-setup-and-primitives.md`](tests/agent-scripts/00-setup-and-primitives.md) | Orientation, SSH env, backup/restore, screenshot & WM primitives | Setup |
| [`tests/agent-scripts/01-cards-and-display.md`](tests/agent-scripts/01-cards-and-display.md) | `CARD-01` .. `CARD-08` (cards, OSD, restart socket race, idle) | Agent-CLI + Visual |
| [`tests/agent-scripts/02-persistence-and-upgrades.md`](tests/agent-scripts/02-persistence-and-upgrades.md) | `DATA-01` .. `DATA-08` (rootfs updates, env encryption, TUI resume) | Agent-CLI + HW |
| [`tests/agent-scripts/03-wifi-and-networking.md`](tests/agent-scripts/03-wifi-and-networking.md) | `WIFI-01` .. `WIFI-05` (two-line IPv6, async scan, `carddeck-wifi`) | Agent-CLI + Visual |
| [`tests/agent-scripts/04-definitions-input-integration.md`](tests/agent-scripts/04-definitions-input-integration.md) | `INT-01` .. `INT-06` (defs, learned shortcuts, CLI, Fcitx/fonts) | Agent-CLI + Visual |
| [`tests/agent-scripts/05-upstream-guards-and-hardware-ssh.md`](tests/agent-scripts/05-upstream-guards-and-hardware-ssh.md) | `UPSTREAM-01` .. `UPSTREAM-06`, `TARGET-01` .. `TARGET-03` (SSH) | Agent-HW (strict) |
| [`tests/agent-scripts/06-physical-human-guided.md`](tests/agent-scripts/06-physical-human-guided.md) | `PHYS-01` .. `PHYS-06` (rfkill switch, kbd, LCD, speaker, AC/bat) | Human + Agent |

---

## Cards and display

- **CARD-01 — Fresh boot** `[Host, Agent-CLI]`
  With an uninitialized `/var/lib/carddeck` state directory, `card-launcher`
  and one factory shell card (`CardDeck-Shell`) start. No browser card starts.
  Close the shell card (`Alt+Q` / clean exit) and reboot; it must not be seeded
  again.
- **CARD-02 — Switching and OSD** `[Agent-Visual]`
  On both display stacks, switch fullscreen cards via `F8`/`F9` and
  `Alt+Tab`/`Alt+Shift+Tab`. Capture timestamped screenshots (`~0.3 s` and
  `~2.5 s`) to verify the OSD shows the right index and title for ~2 seconds
  and fades cleanly, and that rapid switches never let an older timer hide the
  latest OSD early.
- **CARD-03 — Open and select** `[Host, Agent-CLI, Agent-Visual]`
  Open multiple cards via `Alt+Enter`, `carddeck cards open`, and Card
  Definitions. Select each by click and number key (`1–9`); verify title,
  WM-slot order, focus, fullscreen presentation, and live `cwd`.
- **CARD-04 — Unmanaged windows** `[Host, Agent-CLI]`
  Open a window directly outside `card-launcher`. Verify it is never added to
  the persistent `deck`, does not corrupt managed slot ordering, and stays
  under its creator's lifecycle control.
- **CARD-05 — Closing, restart, and shutdown** `[Host, Agent-CLI]`
  `Alt+Q` removes the selected managed card from `deck`. Reboot, poweroff,
  launcher shutdown, and WM failure must not be mistaken for an intentional
  close of remaining cards. `S42carddeck restart` must stop `card-launcher`
  before the WM and must never let an exiting older launcher unlink a newer
  instance's `card-launcher.sock` (guarded by `(st_dev, st_ino)`). Abruptly
  closed IPC clients must not kill `card-launcher` or `card-run` via `SIGPIPE`.
- **CARD-06 — Application exit** `[Host, Agent-CLI]`
  A clean exit (`0`) closes its card. A non-zero crash retains output
  (`Enter` restarts in place, `Alt+Q` closes, reboot resurrects it while open).
  Direct-app cards must publish their own command label pre-fork, never
  `card-run`.
- **CARD-07 — Dashboard** `[Host, Agent-Visual]`
  CPU, memory, uptime, load, and time update in place without corrupting the
  terminal. Check focused/unfocused behavior and cursor and terminal-mode
  restoration on exit.
- **CARD-08 — Idle behavior** `[Host, Agent-CLI]`
  Verify unfocused `card-launcher` and idle `card-run` instances sleep in
  `poll(2)` with zero background wakeups (`0` wakeups / 5 s per idle card,
  ~`< 1%` total idle CPU on physical YeeLoong 8089).

---

## Persistence and upgrades

- **DATA-01 — Rootfs replacement** `[Agent-CLI, Agent-HW]`
  Create multiple managed cards with distinct titles and working directories,
  plus user files and settings. Update the rootfs while preserving user data
  (`/var/lib`, `/root`, `/home`) and reboot; confirm the new rootfs booted and
  card order, titles, directories, files, and settings survive intact.
- **DATA-02 — Version upgrade** `[Agent-CLI, Agent-HW]`
  Repeat `DATA-01` across different revisions/releases, including any
  state-format migration. Confirm new system files under `/usr` and `/etc` are
  active while existing user data is never reinitialized.
- **DATA-03 — Exported environment** `[Host, Agent-CLI]`
  Set, modify, and `unset` exported variables (including a variable inherited
  at shell startup). Reboot and verify intended values and removals survive,
  while volatile session values (`DISPLAY`, `XDG_RUNTIME_DIR`,
  `DBUS_SESSION_BUS_ADDRESS`) come from the new session.
- **DATA-04 — Environment storage** `[Host]`
  Verify ChaCha20+HMAC-SHA256 save/load round trips, unique nonces, `0600`
  permissions on `.key` and `env.enc`, and rejection of tampered ciphertext.
- **DATA-05 — Foreground resume** `[Host, Agent-CLI]`
  A qualifying foreground TUI (`ICANON == 0`, dwell `>= 15 s`) resumes across
  reboot with exact `argv`, `cwd`, and inline environment, including when the
  terminal receives PTY hangup (`SIGHUP`) on shutdown. A short-lived TUI or
  cooked-mode CLI produces a hint + bash history entry instead of auto-running.
  Verify `reboot`/`poweroff`/`shutdown` commands are excluded from resume.
- **DATA-06 — Application-owned data** `[Agent-CLI]`
  Save an editor document under `/root` and a Rime learned dictionary entry
  under `~/.local/share/fcitx5/rime/`. Update the rootfs, reboot, and confirm
  both survive.
- **DATA-07 — Storage and write failures** `[Agent-CLI]`
  Exercise missing/read-only state directories, interrupted atomic state
  writes, and missing card `cwd` directories on restore; verify graceful
  fallback (no crash, no silent data wipe) and clean subsequent recovery.
- **DATA-08 — Ephemeral and singleton cards** `[Host, Agent-CLI]`
  Ephemeral (`persistent=false`) cards do not return after reboot. Reopening a
  `singleton=true` card focuses the existing card instead of duplicating it.

---

## Wi-Fi and networking

- **WIFI-01 — Launcher status & full IPv6** `[Host, Agent-Visual]`
  `CardDeck-Launcher` renders the two-line `Network` (row 10) + `Address`
  (row 11) block with signal bars, SSID, and full untruncated IPv4 and
  up-to-39-char IPv6 addresses (falling back to the active `ARPHRD_ETHER` wired
  NIC when no wireless adapter exists). Click hitboxes for `[w] WiFi` and
  `[m] Monitor` must use UTF-8 display-column width. Saturated positive RSSI
  (e.g., `rtl8187` `RSSI=13` with `AVG_BEACON_RSSI=-23`) must still render
  valid signal bars instead of `----`.
- **WIFI-02 — Inline Wi-Fi profile pop-up & error handling** `[Host, Agent-CLI, Agent-Visual]`
  Open `[w] WiFi` (`CARD-DECK: WIFI PROFILES`) to switch saved profiles, scan
  and connect to open/secured APs (masked `****` PSK prompt), add hidden SSIDs,
  edit SSID/PSK/priority, forget profiles, disconnect, jump to monitor (`m`),
  and dismiss cleanly (`Esc`/`q`). Verify invalid `< 8`-char PSK rejection and
  wrong-passphrase auth failure (`CTRL-EVENT-SSID-TEMP-DISABLED`) display clean
  error recovery, and Unicode/special-character SSIDs (e.g., CJK, spaces,
  quotes) round-trip via hex encoding and `\xNN` decoding. Verify
  `S40wpa_supplicant` migrates legacy `/etc/wpa_supplicant.conf` into
  `/var/lib/carddeck/wpa_supplicant.conf` (`0600`, injecting `ctrl_interface=`
  and `update_config=1`), survives reboot/rootfs replacement, and exits cleanly
  on wired-only hardware.
- **WIFI-03 — Asynchronous scan events & slow radios** `[Host, Agent-CLI, Agent-HW]`
  Verify `wpa_supplicant` `SOCK_DGRAM` `ATTACH` delivers
  `CTRL-EVENT-SCAN-RESULTS` / `SCAN-FAILED` to `carddeck-wifi`, `[w] WiFi`, and
  `carddeck wifi scan` (`--scan-wait`). After `wpa_supplicant`'s 180 s BSS
  cache expiration (or `wpa_cli bss_flush 0`) leaves only the connected AP,
  opening `carddeck-wifi` (startup auto-scan) or pressing `s` must keep
  `Scanning... (Ns)` active through multi-second sweeps (~8 s on `rtl8187`) and
  populate all nearby APs immediately on completion. Verify `wpa_mon` cleanly
  re-attaches after `S40wpa_supplicant restart` (`CTRL-EVENT-TERMINATING`).
- **WIFI-04 — Full-screen Wi-Fi monitor card** `[Host, Agent-Visual]`
  Open `carddeck-wifi` as a singleton card (`[m] Monitor` / `carddeck wifi
  monitor`). Verify responsive `TIOCGWINSZ`/`SIGWINCH` reflow between wide
  two-pane (`>= 100` cols, zero VT100 `xenl` `\033[K` right-border erasure) and
  compact stacked (`< 100` cols) layouts, 802.11a/b/g through Wi-Fi 7 EHT/MLO
  diagnostics, Nearby APs with co-channel count and 2-column CJK SSID alignment,
  full-width multi-row Throughput & Signal charts (`[r]` resets history),
  disconnected / rfkill-blocked / wired-only fallback views, and DECSET 1004
  focus handling (skipping `iw` forks and redraws while hidden, continuing 1 s
  background throughput/RSSI sampling).
- **WIFI-05 — Kernel RF/network events & CLI** `[Host, Agent-CLI, Human+Agent]`
  Verify `/dev/rfkill` and `NETLINK_ROUTE` wake `card-launcher` and
  `carddeck-wifi` immediately on radio switch or link/IP changes without timer
  polling, and verify `carddeck wifi status|scan|saved|connect|edit|forget|
  disconnect|monitor` (including `--json`) and `wifi.md` skill discovery.

---

## Definitions, input, and integration

- **INT-01 — User definitions** `[Host, Agent-CLI]`
  Create, edit, remove, and launch `~/.config/carddeck/cards.d/*.card`
  definitions; preserve arguments exactly, including empty strings (`""`),
  spaces, and Unicode.
- **INT-02 — Learned shortcuts** `[Host, Agent-CLI]`
  Verify the 15 s TUI dwell threshold, promotion after 2 qualifying runs,
  encrypted `launch-env.enc` replay, 30-day fade-out, explicit
  `promote`/`forget`, and identical lifecycle for initially pre-learned
  shortcuts (`Shell`, `btop`).
- **INT-03 — CLI and overrides** `[Host, Agent-CLI]`
  Exercise `carddeck info`, `cards`, `defs`, `shortcuts`, `wifi`, `im`,
  `reload`, and `docs`; validate `--json` schemas, `~/.agents/skills/carddeck`,
  and persistent `~/.bashrc`, `~/.Xresources`, and `~/.config/sway/local.conf`
  overrides.
- **INT-04 — Input methods and fonts** `[Agent-CLI, Agent-Visual]`
  Toggle Fcitx 5 + Rime (`carddeck im toggle`, `Ctrl+Space`, `Ctrl+Shift`),
  commit Chinese text, and inspect screenshots to confirm candidate display,
  Latin/CJK column alignment, zero glyph clipping, and crisp pixel-bitmap
  Unifont/Terminus rendering (`75-carddeck-bitmaps.conf`).
- **INT-05 — Clipboard** `[Agent-CLI]`
  Verify `tmux` copy buffer and OSC 52 sequences; on X11 verify `xclip` read,
  write, and target queries over SSH (`DISPLAY=:0.0`).
- **INT-06 — Browser capability** `[Agent-CLI, Agent-Visual]`
  Verify Cog/WPE remains usable on x86 Wayland without starting a browser card,
  and verify text-oriented web browsing on X11 (including basic JS/page
  interaction and screenshot verification).

---

## Build, target hardware, and strict upstream bug-fix guards

- **TARGET-01 — Configuration and layering** `[Host]`
  Resolve production target defconfigs cleanly without legacy symbols and build
  isolated images. Verify shared, display-stack (`wayland` vs. `x11`), and
  board overlay precedence so stack-specific packages (e.g., `systemd`/Mesa)
  never leak into lightweight X11 targets.
- **TARGET-02 — MIPS64r1 emulation on Loongson-2F** `[Agent-HW]`
  Run `package/mips64r1-emu/tests/` (`test_mips64r1_emu.c`,
  `test_real_mips64r1.c`) and a real `-march=mips64` workload (e.g. `zstd`
  round-trip SHA-256 check) on target, verifying `SPECIAL2` ops, `PREF`/`prefx`,
  branch delay slots, `/proc/mips64r1_emu` counters, runtime `enabled` toggle,
  and `SIGILL` on MIPS64r2/Loongson-3 opcodes.
- **TARGET-03 — Physical YeeLoong 8089 hardware** `[Agent-HW, Agent-Visual, Human+Agent]`
  Verify over remote SSH (plus human-in-the-loop for physical switches/audio/AC):
  boot & IDE storage health, SM712 2D EXA acceleration & fallback, native
  `1024×600` display & keyboard, RTL8187B Wi-Fi (8 s scan & physical rfkill
  switch), ALSA sound, battery/AC `sysfs` telemetry, and settled idle CPU
  (`< 1%`).

### Upstream bug-fix guards (mandatory strict regressions)

Every upstream patch carried by CardDeck (tracked in
[`docs/upstream-loongson2f-bugs.md`](docs/upstream-loongson2f-bugs.md)) must be
verified explicitly on the affected real hardware after every kernel, X.Org, or
toolchain bump:

- **UPSTREAM-01 — Linux 6.18 `LOONGSON_CHIPCFG` address (`0x1fe00180` vs. `0x1fc00180`)** `[Agent-HW]`
  *Patch:* `board/carddeck/yeeloong-8089/patches/linux/0003-mips-loongson2ef-fix-chipcfg-register-address.patch`
  *Strict assertions on YeeLoong 8089:* `/proc/cpuinfo` reports `wait
  instruction : yes` and `BogoMIPS` ~`528` (not 16× corrupted), `CHIPCFG0` at
  `0x1fe00180` has valid divider bits `[2:0]`, and `cpufreq/stats/trans_table`
  records real frequency transitions.
- **UPSTREAM-02 — Linux 6.18 `loongson2_cpufreq` `->get()` implementation** `[Agent-HW]`
  *Patch:* `board/carddeck/yeeloong-8089/patches/linux/0001-cpufreq-loongson2-implement-get-from-chipcfg.patch`
  *Strict assertions on YeeLoong 8089:* Zero `cpufreq_policy_online: ->get()
  failed` errors in `dmesg`, `scaling_driver` equals `loongson2`, and
  `scaling_cur_freq` transitions cleanly across `199–797 MHz` under idle vs.
  CPU load.
- **UPSTREAM-03 — Linux 6.18 `cs5536_mfgpt` RMW IRQ routing** `[Agent-HW]`
  *Patch:* `board/carddeck/yeeloong-8089/patches/linux/0002-mips-loongson2ef-preserve-cs5536-pic-zsel-in-mfgpt.patch`
  *Strict assertions on YeeLoong 8089:* `current_clocksource` equals `mfgpt`,
  monotonic clock stays accurate across DVFS transitions, and PMON-configured
  CS5536 southbridge IRQs (USB/RTL8187B, IDE, audio, EC) remain functional.
- **UPSTREAM-04 — Linux 6.18 `pata_amd` CS5536 IDE IRQ 14 mask while frozen** `[Agent-HW]`
  *Patch:* `board/carddeck/yeeloong-8089/patches/linux/0004-ata-pata_amd-mask-cs5536-irq-while-frozen-on-lemote2f.patch`
  *Strict assertions on YeeLoong 8089:* Zero `irq 14: nobody cared!` or
  `Disabling IRQ #14` messages in `dmesg` with `CS5536_MFGPT` active, clean
  DMA IDE IRQ 14 counts in `/proc/interrupts`, and bit-exact disk read/write
  checksum verification across reboots.
- **UPSTREAM-05 — X.Org `xf86-video-siliconmotion` MIPS VGAHW/MMIO (no PIO)** `[Agent-HW, Agent-Visual]`
  *Patch:* `board/carddeck/yeeloong-8089/patches/xdriver_xf86-video-siliconmotion/0001-mips-use-vgahw-and-mmio-instead-of-pio.patch`
  *Strict assertions on YeeLoong 8089:* `Xorg.0.0.log` loads `siliconmotion`
  with 2D EXA acceleration (`SMI_GEReset = 0`) and zero MIPS port-I/O faults,
  and live X11 screenshot inspection confirms clean `1024×600` rendering.
- **UPSTREAM-06 — Loongson-2F ISA parity (`mod.g` sign-extension, `.g` arithmetic, 3-op FMA)** `[Agent-HW]`
  *Patch:* `board/carddeck/qemu-loongson2f/patches/qemu/0001-target-mips-loongson2f-arithmetic-and-fma.patch`
  *Strict assertion:* `board/carddeck/qemu-loongson2f/tests/test_loongson2f_isa.c`
  passes identically on real Loongson-2F silicon and any patched Loongson-2F
  runner across all 12 `.g` integer ops (including signed negative `mod.g`),
  all 8 3-operand FMA ops, and all 3 negative `SIGILL` checks (`MIPS64r2 seb`,
  `MIPS-IV 4-op madd.d`, `Loongson-3 gsldxc1`).
