# CardDeck regression test plan

This plan translates `DESIGN.md` into behavioral regression cases. A case is
not considered passed merely because it appears here or because its components
build. Record the revision, image and runner versions, target, result, and any
limitations when reporting a run.

## Test environments and safety

- **Host:** Run the existing host tests and validate all target defconfigs.
- **x86 QEMU:** Exercise the Wayland/Sway/Foot image, including a graphical
  session for keyboard, pointer, OSD, fonts, and input-method tests.
- **Loongson-2F QEMU:** Exercise the Malta X11/ratpoison/xterm image using a
  compatible external QEMU runner. QEMU is a runner, not a final delivery.
- **YeeLoong 8089:** Repeat applicable X11 tests on the physical machine;
  emulation does not establish hardware support.

Use isolated Buildroot output directories and disposable test disks. Back up
user data and never rebuild or overwrite an image used by a running guest.
For upgrade tests, shut the guest down and preserve its separate data disk
while replacing the root image. Do not format or reuse a real user's disk.

Existing host suites:

```sh
python3 -m unittest discover -s package/card-launcher/tests -v
python3 -m unittest discover -s board/carddeck/qemu-x86_64/tests -v
python3 -m unittest discover -s board/carddeck/qemu-loongson2f/tests -v
```

The host tests use mocks or pseudo-terminals for some behaviors; they do not
replace guest, graphical, upgrade, or physical-hardware testing. See
`package/mips64r1-emu/tests/` and
`board/carddeck/qemu-loongson2f/tests/test_loongson2f_isa.c` for
target-side instruction tests.

## Cards and display

- **CARD-01 — Fresh boot:** With a new data disk, the launcher and one factory
  shell card start. No browser card starts. Close the shell card and reboot;
  it must not be seeded again.
- **CARD-02 — Switching and OSD:** On both display stacks, F8/F9 and
  Alt+Tab/Alt+Shift+Tab switch fullscreen cards. The OSD shows the correct
  index and title for about two seconds. Rapid switches must not let an older
  timeout hide the latest OSD early.
- **CARD-03 — Open and select:** Open multiple cards with Alt+Enter and card
  definitions. Select each by click and number key; verify title, order,
  focus, fullscreen presentation, and working directory.
- **CARD-04 — Unmanaged windows:** Open a window outside the card manager.
  Verify it is not added to the managed persistent deck and remains under its
  creator's lifecycle control.
- **CARD-05 — Closing and shutdown:** Alt+Q removes the selected managed card
  from the deck. Reboot, poweroff, launcher shutdown, and WM failure must not
  be mistaken for an intentional close of remaining cards.
- **CARD-06 — Application exit:** A clean app exit closes its card. A failing
  or crashed app leaves output visible, Enter retries, and Alt+Q closes it.
  Check behavior across reboot while the failed card is still open.
- **CARD-07 — Dashboard:** CPU, memory, uptime, load, and time update in place
  without corrupting the terminal. Check focused/unfocused behavior and cursor
  and terminal-mode restoration on exit.
- **CARD-08 — Idle behavior:** Verify the launcher and card runtime respond to
  events without repeated background polling or idle wakeups.

## Persistence and upgrades

- **DATA-01 — Root-image replacement:** Create multiple managed cards with
  distinct titles and working directories, plus user files and settings.
  Shut down, regenerate the root image, and boot it with the original data
  disk. Card order, titles, directories, files, and settings must survive;
  confirm the new root image was actually booted.
- **DATA-02 — Version upgrade:** Repeat DATA-01 across different branch
  revisions or releases, including any state-format migration. Verify upgraded
  system files are visible and existing user data is not reinitialized.
- **DATA-03 — Exported environment:** Set, modify, and unset exported
  variables, including a variable inherited at shell startup. Reboot and
  replace the root image; verify the intended values and removals survive,
  while volatile session values such as `DISPLAY` come from the new session.
- **DATA-04 — Environment storage:** Check environment save/load round trips,
  restrictive key and data permissions, and rejection of corrupted saved data.
- **DATA-05 — Foreground resume:** A qualifying foreground TUI resumes with
  the saved arguments, directory, and environment. A short-lived TUI or a
  cooked-mode CLI command produces a hint instead of automatically running.
  Check shutdown, restart, and power-command exclusions.
- **DATA-06 — Application-owned data:** Save an editor document and a Rime
  learned dictionary entry. Replace the root image and confirm both survive.
  CardDeck cannot restore application-internal state that the app never saves.
- **DATA-07 — Disk and initialization failures:** Check absent, invalid,
  wrongly labelled, and root-image-as-data disks; do not format existing
  data or silently claim persistence. Exercise first-boot copy failures,
  failed mounts, interrupted state writes, and subsequent recovery.
- **DATA-08 — Ephemeral and singleton cards:** Ephemeral cards do not return
  after reboot. Reopening a singleton focuses its existing card instead of
  creating a duplicate.

## Definitions, input, and integration

- **INT-01 — User definitions:** Create, edit, remove, and launch definitions;
  preserve arguments exactly, including empty strings, spaces, and Unicode.
- **INT-02 — Learned shortcuts:** Verify the TUI dwell threshold, promotion
  after two qualifying runs, 30-day fade-out, explicit promotion, and
  forgetting. Check the same lifecycle for initially seeded shortcuts.
- **INT-03 — CLI and overrides:** Exercise `carddeck info`, `cards`, `defs`,
  `shortcuts`, `im`, `reload`, and `docs`; validate JSON output, the skill
  link, and persistent shell, terminal, and WM overrides.
- **INT-04 — Input methods and fonts:** On Wayland, XWayland, and native X11
  where applicable, toggle Fcitx/Rime, type Chinese, and verify candidate
  display. Check Latin/CJK alignment, clipping, and fallback glyphs.
- **INT-05 — Clipboard:** Test tmux mouse copy and OSC 52. On X11 also test
  `xclip` clipboard reads/writes and target queries.
- **INT-06 — Browser capability:** Verify Cog/WPE remains usable on x86
  without starting a browser card. Test the documented text-oriented web
  capability on X11, including basic JavaScript and page interaction.

## Build and target-specific checks

- **TARGET-01 — Configuration and layering:** Resolve all three defconfigs
  without legacy symbols and build isolated images. Verify shared, display,
  and target overlay precedence and that stack-specific dependencies do not
  leak into the wrong target.
- **TARGET-02 — Loongson-2F QEMU:** Boot the actual CardDeck guest and check
  CPU/ISA, graphics, keyboard, storage, and networking. Run the positive and
  negative instruction tests and repeat DATA-01 on this target.
- **TARGET-03 — MIPS emulation:** Run the supplied instruction and
  compiler-generated workload tests, including delay slots and unsupported
  instruction handling.
- **TARGET-04 — Physical YeeLoong:** On the actual device, test boot and
  storage, SM712 acceleration and fallback, display and keyboard, Wi-Fi,
  sound, battery, idle/DVFS, and storage stability. Preserve existing
  partitions and do not infer these results from QEMU.
