# 01 — Agent Playbook: Cards and Display (`CARD-01` .. `CARD-08`)

**Prerequisites:** Complete `00-setup-and-primitives.md` (export GUI env vars,
create state backup `$BACKUP`, and install screenshot primitive `/tmp/xgrab` or
`grim`).

---

## `CARD-01` — Fresh Boot & Never-Reseed After Close

**Goal:** Verify that a fresh state directory seeds `CardDeck-Shell` once (with
no browser card), and that closing the last shell card leaves `deck` empty so
it is never re-seeded on restart/reboot.

**Steps:**
1. Ensure `$BACKUP` exists (from `00-setup-and-primitives.md`).
2. Stop CardDeck, remove `/var/lib/carddeck/deck` and `/var/lib/carddeck/cards`,
   and restart CardDeck:
   ```sh
   /etc/init.d/S42carddeck stop 2>/dev/null || systemctl stop carddeck
   rm -rf /var/lib/carddeck/deck /var/lib/carddeck/cards /var/lib/carddeck/next-id
   /etc/init.d/S42carddeck start 2>/dev/null || systemctl start carddeck
   sleep 6
   ```
3. Inspect managed cards and running processes:
   ```sh
   carddeck cards list
   ps w | grep -iE 'cog|wpe|firefox|chromium|lynx|w3m' | grep -v grep || true
   ```
   - **Check 1:** Exactly 1 managed card exists (`CardDeck-Shell`), and **zero**
     browser card processes started.
4. Close the seeded shell card via WM close (Primitive B: focus slot 1, then
   `ratpoison -c delete` on X11 or `swaymsg kill` on Wayland), wait 2 s, and
   inspect `/var/lib/carddeck/deck`:
   ```sh
   test -f /var/lib/carddeck/deck && wc -l /var/lib/carddeck/deck
   ```
   - **Check 2:** `/var/lib/carddeck/deck` exists and has `0` lines (empty file,
     not deleted).
5. Restart CardDeck (or `reboot` if authorized), wait 6 s, and re-check:
   ```sh
   /etc/init.d/S42carddeck restart 2>/dev/null || systemctl restart carddeck
   sleep 6
   carddeck cards list
   ```
   - **Check 3:** Still `0` managed cards (`CardDeck-Shell` was NOT re-seeded).
6. Restore `$BACKUP` before continuing to `CARD-02` (or leave clean state).

**PASS:** Checks 1, 2, and 3 all succeed.

---

## `CARD-02` — Card Switching & 2-Second OSD Timing (Screenshot Analysis)

**Goal:** Verify fullscreen card switching and OSD appearance/disappearance,
including rapid switches without premature hiding.

**Steps:**
1. Ensure at least 2 managed cards exist (`carddeck cards list`; if `< 2`, open
   two via `carddeck cards open --title CardDeck-OSD-A -- /bin/bash -l` and
   `carddeck cards open --title CardDeck-OSD-B -- /bin/bash -l`).
2. Switch to card A, wait 3 s so any previous OSD clears, then switch to card B
   and capture **two timestamped screenshots**:
   - Immediately at `t = +0.3 s`: capture `card02-osd-visible.png` (Primitive A).
   - After `t = +2.6 s` (no input in between): capture `card02-osd-cleared.png`.
3. Inspect both PNGs with your vision tool:
   - **Check 1 (`card02-osd-visible.png`):** Fullscreen card B is displayed with
     a crisp OSD banner showing card B's exact WM slot number and title
     (`CardDeck-OSD-B`), readable with no garbled characters.
   - **Check 2 (`card02-osd-cleared.png`):** The OSD banner is completely gone
     and left zero visual artifacts on the terminal underneath.
4. **Rapid-switch test:** Switch `A -> B -> A` within 0.8 s total (`sleep 0.3`
   between switches), wait `1.0 s` after the **last** switch, capture
   `card02-osd-rapid.png`, and inspect with vision:
   - **Check 3 (`card02-osd-rapid.png`):** The OSD is STILL visible showing the
     **latest** card (`CardDeck-OSD-A`), proving the earlier switch's 2 s timer
     did not prematurely dismiss it.

**PASS:** All 3 visual checks pass.

---

## `CARD-03` — Open, Order, Select & Working Directory (Screenshot Analysis)

**Goal:** Verify opening multiple cards with custom titles/cwds, WM-slot order
synchronization on `CardDeck-Launcher`, and selecting cards by slot.

**Steps:**
1. Open two cards with distinct titles and working directories:
   ```sh
   mkdir -p /tmp/card03-a /tmp/card03-b
   carddeck cards open --title CardDeck-Alpha --cwd /tmp/card03-a -- /bin/bash -l
   carddeck cards open --title CardDeck-Beta  --cwd /tmp/card03-b -- /bin/bash -l
   sleep 2
   ```
2. Query live slots and CLI list:
   ```sh
   carddeck-wm slots
   carddeck cards list
   ```
   - **Check 1:** Both `CardDeck-Alpha` (`/tmp/card03-a`) and `CardDeck-Beta`
     (`/tmp/card03-b`) appear with matching IDs and valid WM slots.
3. Focus Slot `0` (`CardDeck-Launcher`), wait 3 s for OSD fade, capture
   `card03-launcher.png`, and inspect with vision:
   - **Check 2:** Under `Open Cards`, both cards appear in exact WM slot order
     showing their live foreground label and `/tmp/card03-a` / `/tmp/card03-b`.
4. Focus each card via `carddeck-wm focus <id>`, wait 0.5 s, and capture
   `card03-focus.png`:
   - **Check 3:** Selected card fills the entire screen (no borders/titlebars,
     no overlap), and shell prompt reflects the card's `cwd`.
5. Clean up both test cards via WM close and `rm -rf /tmp/card03-a /tmp/card03-b`.

**PASS:** Checks 1, 2, and 3 succeed.

---

## `CARD-04` — Unmanaged Windows Stay Outside Managed Deck

**Goal:** Verify a window started directly outside `card-launcher` never enters
`/var/lib/carddeck/deck` or corrupts managed cards.

**Steps:**
1. Record baseline deck contents:
   ```sh
   BEFORE=$(cat /var/lib/carddeck/deck)
   ```
2. Launch an unmanaged terminal window directly (bypassing `card-launcher`):
   - **X11:** `DISPLAY=:0.0 xterm -T Unmanaged-Win -e sleep 30 & UPID=$!`
   - **Wayland:** `foot -T Unmanaged-Win sleep 30 & UPID=$!`
3. Wait 2 s and check:
   ```sh
   carddeck cards list
   AFTER=$(cat /var/lib/carddeck/deck)
   test "$BEFORE" = "$AFTER" && echo "DECK_UNCHANGED"
   ```
   - **Check 1:** `DECK_UNCHANGED` printed; `Unmanaged-Win` does NOT appear in
     `carddeck cards list` or `/var/lib/carddeck/deck`.
4. Focus `CardDeck-Launcher` (Slot `0`), wait 1 s, and verify `card-launcher`
   did not crash and still lists all managed cards properly.
5. Terminate the unmanaged window (`kill "$UPID"`) and confirm `deck` is still
   unchanged.

**PASS:** Unmanaged window stayed invisible to persistent `deck` and caused zero
errors in `card-launcher`.

---

## `CARD-05` — Closing, Service Restart Socket Safety & `SIGPIPE` Resilience

**Goal:** Verify `Alt+Q` removes only the closed card, `S42carddeck restart`
preserves `/run/user/0/card-launcher.sock` (no stale-instance unlink race), and
abruptly closed IPC clients never kill `card-launcher`.

**Steps:**
1. Record initial `card-launcher` PID and open a temporary managed card:
   ```sh
   carddeck cards open --title CardDeck-CloseMe -- /bin/bash -l
   sleep 2
   CLOSE_ID=$(for id in $(cat /var/lib/carddeck/deck); do
       [ "$(cat "/var/lib/carddeck/cards/$id/title" 2>/dev/null)" = "CardDeck-CloseMe" ] && { echo "$id"; break; }
   done)
   test -n "$CLOSE_ID"
   ```
2. Close that card via WM delete (`carddeck-wm focus "$CLOSE_ID"`, then
   `ratpoison -c delete` / `swaymsg kill`), wait 1 s:
   - **Check 1:** `CLOSE_ID` is removed from `/var/lib/carddeck/deck` and
     `/var/lib/carddeck/cards/$CLOSE_ID` no longer exists; all other cards remain.
3. Run a full service restart (`S42carddeck restart` on X11, `systemctl restart
   carddeck` on Wayland), wait 6 s, and verify:
   ```sh
   ls -la /run/user/0/card-launcher.sock
   carddeck cards list
   ```
   - **Check 2:** `/run/user/0/card-launcher.sock` **exists** as a live socket
     (`srwx------`) — proving the old `card-launcher` did not unlink the new
     socket — and all remaining managed cards were restored.
4. Send an immediate-disconnect IPC probe (`SIGPIPE` test) and confirm
   `card-launcher` survives and still accepts `--open`:
   ```sh
   LPID=$(pidof card-launcher)
   # Connect and immediately close without reading reply
   nc -U /run/user/0/card-launcher.sock </dev/null >/dev/null 2>&1 || true
   sleep 0.5
   test "$(pidof card-launcher)" = "$LPID" && echo "ALIVE_AFTER_SIGPIPE"
   ```
   - **Check 3:** `ALIVE_AFTER_SIGPIPE` printed and `card-launcher` PID is unchanged.

**PASS:** Checks 1, 2, and 3 succeed.

---

## `CARD-06` — Application Exit & Crash Retention

**Goal:** Verify clean exit closes a card, non-zero exit keeps scrollback
visible with crash indicator and restarts on `Enter`, and direct-app cards
never report `card-run` as their `fg` label.

**Steps:**
1. Open a clean-exit direct card, capture its ID while active, and wait for it to exit:
   ```sh
   carddeck cards open --title CardDeck-CleanExit -- /bin/sh -c 'sleep 3; exit 0'
   sleep 1
   CLEAN_ID=$(for id in $(cat /var/lib/carddeck/deck); do
       [ "$(cat "/var/lib/carddeck/cards/$id/title" 2>/dev/null)" = "CardDeck-CleanExit" ] && { echo "$id"; break; }
   done)
   test -n "$CLEAN_ID"
   sleep 3
   (grep -qx "$CLEAN_ID" /var/lib/carddeck/deck || test -d "/var/lib/carddeck/cards/$CLEAN_ID") && echo "STILL_OPEN" || echo "CLOSED_CLEANLY"
   ```
   - **Check 1:** `CLEAN_ID` was found and `CLOSED_CLEANLY` is printed.
2. Open a crashing direct card:
   ```sh
   carddeck cards open --title CardDeck-CrashTest -- /bin/sh -c 'echo CRASH_MARKER_42; exit 7'
   sleep 2
   CID=$(for id in $(cat /var/lib/carddeck/deck); do
       [ "$(cat "/var/lib/carddeck/cards/$id/title" 2>/dev/null)" = "CardDeck-CrashTest" ] && { echo "$id"; break; }
   done)
   test -n "$CID"
   cat "/run/user/0/carddeck-fg-$CID"
   ```
   - **Check 2:** Card `$CID` remains open in `deck`, its `fg` file shows a
     crash/command label (never bare `card-run`).
3. Focus card `$CID` (`carddeck-wm focus "$CID"`), capture `card06-crash.png`,
   and inspect with vision:
   - **Check 3:** Terminal shows `CRASH_MARKER_42` and the exit-code / `Enter`
     to restart / `Alt+Q` to close prompt.
4. Close card `$CID` cleanly via WM delete and confirm removal from `deck`.

**PASS:** Checks 1, 2, and 3 succeed.

---

## `CARD-07` — Live Dashboard Rendering & Restoration (Screenshot Analysis)

**Goal:** Verify `CardDeck-Launcher` updates CPU/memory/uptime/load/time in
place cleanly without corrupting layout or leaving extra scroll lines.

**Steps:**
1. Focus Slot `0` (`CardDeck-Launcher`), wait 3 s (for OSD fade), capture
   `card07-t0.png`.
2. Wait 4 s (2 dashboard ticks), capture `card07-t1.png`.
3. Inspect both PNGs with vision:
   - **Check 1:** `Time` advanced by ~4 s between `card07-t0.png` and
     `card07-t1.png`; `CPU`, `Memory`, `Uptime`, `Load avg`, `Network`, and
     `Address` all align cleanly on their fixed rows with zero line wrap,
     duplicate headers, or stray escape characters.
   - **Check 2:** Cursor is hidden while dashboard is active.

**PASS:** Checks 1 and 2 pass.

---

## `CARD-08` — Event-Driven Zero Background Polling (Idle CPU)

**Goal:** Verify unfocused `card-launcher` and idle `card-run` instances do not
wake up in the background.

**Steps:**
1. Focus a plain idle shell card (NOT Slot `0` and NOT `btop`), wait 5 s so
   everything settles.
2. Sample CPU ticks (`utime + stime`, fields 14 & 15 of `/proc/<pid>/stat`)
   and voluntary context switches (`voluntary_ctxt_switches` in
   `/proc/<pid>/status`) for `card-launcher` and one idle `card-run` over a
   5-second quiet window:
   ```sh
   LPID=$(pidof card-launcher)
   RPID=$(pidof card-run | awk '{print $1}')
   S1=$(awk '/voluntary_ctxt_switches/{print $2}' /proc/$LPID/status)
   R1=$(awk '/voluntary_ctxt_switches/{print $2}' /proc/$RPID/status)
   sleep 5
   S2=$(awk '/voluntary_ctxt_switches/{print $2}' /proc/$LPID/status)
   R2=$(awk '/voluntary_ctxt_switches/{print $2}' /proc/$RPID/status)
   echo "launcher_ctx_delta=$((S2 - S1)) card_run_ctx_delta=$((R2 - R1))"
   ```
   - **Check 1:** `launcher_ctx_delta == 0` (or `<= 1` if a DHCP/RA netlink
     event arrived) and `card_run_ctx_delta == 0`.
3. Sample total system idle % over 5 s from `/proc/stat`:
   - **Check 2:** On idle YeeLoong 8089, settled CPU usage is `< 3%` (typically
     `~0.8%`).

**PASS:** Checks 1 and 2 succeed.
