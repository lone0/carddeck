# 04 — Agent Playbook: Definitions, Input & Integration (`INT-01` .. `INT-06`)

**Prerequisites:** Complete `00-setup-and-primitives.md` (GUI env vars exported,
backup `$BACKUP` saved, screenshot primitive ready).

---

## `INT-01` — User Card Definitions (Empty Args, Spaces & Unicode)

**Goal:** Verify `~/.config/carddeck/cards.d/*.card` creation, listing,
launching with tricky argument quoting (`""`, spaces, CJK Unicode), and removal.

**Steps:**
1. Define a test card passing an empty string `""`, a spaced argument, and a
   CJK Unicode argument:
   ```sh
   carddeck defs define 88-argtest \
     --name "ArgTest" --key z --cwd /tmp --ephemeral -- \
     /bin/sh -c 'printf "<%s>\n" "$1" "$2" "$3" > /tmp/int01.out; sleep 2' -- "" "hello world" "你好CardDeck"
   carddeck defs list --json
   ```
   - **Check 1:** `88-argtest` appears in `carddeck defs list --json` and
     `/root/.config/carddeck/cards.d/88-argtest.card` exists.
2. Focus Slot `0` (`CardDeck-Launcher`) and confirm `[z] ArgTest` renders under
   `Launch` (capture `int01-launcher.png` if verifying visually), then trigger
   the definition (press `z` or launch via `carddeck cards open`):
   - Wait 3 s and verify `/tmp/int01.out`:
     ```sh
     cat /tmp/int01.out
     ```
   - **Check 2:** Exact 3 lines:
     ```text
     <>
     <hello world>
     <你好CardDeck>
     ```
3. Remove the test definition and temp file:
   ```sh
   carddeck defs remove 88-argtest
   rm -f /tmp/int01.out
   ```
   - **Check 3:** `88-argtest` no longer appears in `carddeck defs list --json`.

**PASS:** Checks 1, 2, and 3 succeed.

---

## `INT-02` — Auto-Learned Shortcuts Lifecycle (Promotion, Replay & 30-Day Fade-Out)

**Goal:** Verify `/var/lib/carddeck/shortcuts/` inspection, promotion to a user
`.card` file, fade-out of 31-day-old entries, and forgetting.

**Steps:**
1. Inspect existing learned shortcuts:
   ```sh
   carddeck shortcuts list --json
   ```
   - **Check 1:** Valid JSON array; active shortcuts (`count >= 2`, recent
     `last_used`) appear under `Launch` on `CardDeck-Launcher`.
2. Create a synthetic shortcut entry under `/var/lib/carddeck/shortcuts/testsc01`
   to test `promote`, 30-day fade-out, and `forget` without touching real user
   shortcuts:
   ```sh
   SC=/var/lib/carddeck/shortcuts/testsc01
   mkdir -p "$SC"
   printf 'TestLearned' > "$SC/title"
   printf '/bin/sh\0-c\0sleep 1\0' > "$SC/argv"
   printf '/tmp' > "$SC/cwd"
   NOW=$(date +%s)
   printf 'count=3\nfirst_used=%s\nlast_used=%s\n' "$NOW" "$NOW" > "$SC/meta"
   carddeck shortcuts list --json | grep -q '"status":"active"' && echo "ACTIVE_OK"
   ```
3. Age `last_used` by 31 days (`NOW - 31*86400`) and check fade-out status:
   ```sh
   OLD=$((NOW - 31 * 86400))
   printf 'count=3\nfirst_used=%s\nlast_used=%s\n' "$OLD" "$OLD" > "$SC/meta"
   carddeck shortcuts list --json | grep -q '"status":"faded"' && echo "FADED_OK"
   ```
   - **Check 2:** `ACTIVE_OK` then `FADED_OK` printed (faded shortcut disappears
     from `Launch`).
4. Test `promote` and `forget`:
   ```sh
   carddeck shortcuts promote testsc01 --name "PromotedTest" --key y
   test -f /root/.config/carddeck/cards.d/50-testsc01.card && echo "PROMOTED_OK"
   carddeck shortcuts forget testsc01
   test ! -d "$SC" && echo "FORGOT_OK"
   carddeck defs remove 50-testsc01
   ```
   - **Check 3:** `PROMOTED_OK` and `FORGOT_OK` printed; cleaned up cleanly.

**PASS:** Checks 1, 2, and 3 succeed.

---

## `INT-03` — On-Device `carddeck` CLI, Skill Link & User Overrides

**Goal:** Verify all `carddeck` CLI subcommands, valid JSON schemas, the single
vendor-neutral skill symlink, and user dotfile overrides.

**Steps:**
1. Exercise CLI matrix:
   ```sh
   carddeck info --json
   carddeck cards list
   carddeck defs list --json
   carddeck shortcuts list --json
   carddeck wifi status --json || true
   carddeck im status
   carddeck docs | head -n 20
   ```
   - **Check 1:** All commands exit `0` and all `--json` endpoints emit valid,
     parseable JSON.
2. Verify vendor-neutral agent skill symlink and frontmatter:
   ```sh
   readlink -f /root/.agents/skills/carddeck
   head -n 10 /root/.agents/skills/carddeck/SKILL.md
   ls /usr/share/carddeck/skill/
   ```
   - **Check 2:** Symlink resolves to `/usr/share/carddeck/skill`; directory
     contains `SKILL.md`, `cards.md`, `wifi.md`, `shell.md`, `display.md`.
3. Verify `~/.bashrc` prompt override preserves the `card-env.bash` hook:
   - Check `/etc/profile.d/90-user-bashrc.sh` exists and `bash -l -c 'declare -F __carddeck_save_env'`
     succeeds even when `~/.bashrc` sets a custom `PS1`.
4. Verify `carddeck reload fonts` exits `0`.

**PASS:** Checks 1, 2, 3, and 4 succeed.

---

## `INT-04` — Input Methods (Fcitx 5 + Rime) & Bitmap CJK Fonts (Screenshot Analysis)

**Goal:** Verify Fcitx 5 + Rime is active, toggleable, and renders crisp
pixel-bitmap Terminus + GNU Unifont Latin/CJK text without blur or clipping.

**Steps:**
1. Check Fcitx 5 runtime and config:
   ```sh
   ps w | grep '[f]citx5'
   carddeck im status
   carddeck im toggle
   sleep 0.5
   carddeck im status
   carddeck im toggle
   cat /etc/xdg/fcitx5/config
   cat /etc/fonts/conf.d/75-carddeck-bitmaps.conf
   ```
   - **Check 1:** `fcitx5` is running; `carddeck im toggle` switches cleanly
     between `keyboard-us` and `rime` (and back).
2. Open a temporary demo card displaying mixed ASCII, Simplified Chinese,
   Japanese, Korean, and box-drawing glyphs:
   ```sh
   carddeck cards open --ephemeral --title CardDeck-FontCheck -- /bin/sh -c '
     clear
     carddeck info
     printf "\n欢迎使用 CardDeck！  CardDeckへようこそ！  CardDeck에 오신 것을 환영합니다!\n"
     printf "┌────────┬────────┐\n│ 中文测试 │ 123456 │\n└────────┴────────┘\n"
     sleep 15
   '
   sleep 2
   ```
   Focus `CardDeck-FontCheck`, capture `int04-fonts.png` (Primitive A), and
   inspect with your vision tool:
   - **Check 2 (`int04-fonts.png`):** Latin (`Terminus`) and CJK (`Unifont`)
     glyphs are crisp 16 px pixel bitmaps (no blurry antialiased outlines, no
     missing tofu boxes `□`, no vertical clipping), and the box borders align
     cleanly around the 2-column-wide Chinese characters (`中文测试` = 8 cols =
     `123456` + 2 spaces).

**PASS:** Checks 1 and 2 pass.

---

## `INT-05` — Clipboard (`tmux`, OSC 52 & X11 `xclip`)

**Goal:** Verify clipboard read/write works cleanly on the live display stack.

**Steps:**
1. **On X11 (`xclip`):**
   ```sh
   MARKER="carddeck_clip_$(date +%s)"
   printf '%s' "$MARKER" | DISPLAY=:0.0 xclip -selection clipboard -i
   GOT=$(DISPLAY=:0.0 xclip -selection clipboard -o)
   TARGETS=$(DISPLAY=:0.0 xclip -selection clipboard -o -t TARGETS)
   echo "got=$GOT targets=$TARGETS"
   test "$GOT" = "$MARKER" && echo "XCLIP_OK"
   ```
   - **Check 1:** `XCLIP_OK` printed and `TARGETS` includes `UTF8_STRING` /
     `STRING`.
2. **On Wayland (`wl-copy`/`wl-paste`):** Run the equivalent round-trip with
   `wl-copy` / `wl-paste`.
3. **`tmux` buffer check:**
   ```sh
   tmux -L carddeck-test new-session -d 'sleep 5'
   tmux -L carddeck-test set-buffer "tmux_clip_ok"
   tmux -L carddeck-test show-buffer
   tmux -L carddeck-test kill-server
   ```
   - **Check 2:** Prints `tmux_clip_ok`.

**PASS:** Checks 1 and 2 succeed.

---

## `INT-06` — On-Demand Browser Capability (No Auto-Start Browser Card)

**Goal:** Verify browser tooling is available on demand without spawning an
unwanted browser card at boot.

**Steps:**
1. Confirm no browser card exists in `/var/lib/carddeck/deck` or `ps w`.
2. **On x86 Wayland:** Verify `which cog` exists and `cog --version` exits `0`.
3. **On X11 (YeeLoong):** Check installed text-oriented web browser (e.g.,
   `which w3m lynx links elinks` if included in the target image), open a local
   test HTML file (`echo '<h1>CardDeck Web OK</h1>' > /tmp/test.html`) inside
   an ephemeral card, capture `int06-browser.png`, and visually verify
   `CardDeck Web OK` renders cleanly (or mark `SKIP` if no browser package is
   configured on that minimal target defconfig).
4. Clean up `/tmp/test.html`.

**PASS:** No auto-started browser card, and on-demand browser capability matches
target defconfig.
