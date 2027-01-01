# 02 — Agent Playbook: Persistence and Upgrades (`DATA-01` .. `DATA-08`)

**Prerequisites:** Complete `00-setup-and-primitives.md` (state backup
`$BACKUP` created). Confirm with the user before running reboot or rootfs
update cases (`DATA-01`, `DATA-02`, `DATA-03`, `DATA-05`, `DATA-06`).

---

## `DATA-01` — Rootfs Replacement Preserves Deck & User Data

**Goal:** Prove replacing the root filesystem while preserving `/var`, `/root`,
and `/home` keeps all open cards, order, titles, `cwd`s, and user files intact,
and confirm the new rootfs actually booted.

**Steps:**
1. Create a distinct pre-upgrade marker and two managed cards:
   ```sh
   mkdir -p /root/data01-work
   echo "KEEP_USER_FILE_$(date +%s)" > /root/data01-work/note.txt
   carddeck cards open --title CardDeck-D1A --cwd /root/data01-work -- /bin/bash -l
   carddeck cards open --title CardDeck-D1B --cwd /etc -- /bin/bash -l
   sleep 2
   BEFORE_DECK=$(cat /var/lib/carddeck/deck)
   BEFORE_LIST=$(carddeck cards list)
   ```
2. Deploy the newly built `rootfs.tar.gz` safely (if testing a real rootfs
   upgrade; ask user for the tarball path):
   - Upload via default SFTP `scp` (never `scp -O` from virtiofs) to ext4
     `/_staging_rootfs.tar.gz` (never tmpfs `/var/tmp`).
   - Verify SHA-256 against `SHA256SUMS` and run `gzip -t /_staging_rootfs.tar.gz`.
   - Extract preserving persistent data:
     ```sh
     printf './var\n./root\n./home\n./etc/resolv.conf\n' > /tmp/extract-exclude.txt
     /bin/busybox gzip -dc /_staging_rootfs.tar.gz | \
       /bin/busybox tar -x -f - -C / -X /tmp/extract-exclude.txt
     rm -f /_staging_rootfs.tar.gz /tmp/extract-exclude.txt
     sync
     ```
3. Reboot the target (`reboot`), poll SSH until it comes back up, wait 10 s for
   CardDeck to restore all cards, and verify:
   ```sh
   uptime
   ls -l /usr/bin/card-launcher
   cat /root/data01-work/note.txt
   cat /var/lib/carddeck/deck
   carddeck cards list
   ```
   - **Check 1:** `uptime` confirms fresh boot and `/usr/bin/card-launcher`
     timestamp matches the new rootfs.
   - **Check 2:** `/root/data01-work/note.txt` is intact; `deck` IDs, card
     order, titles (`CardDeck-D1A`, `CardDeck-D1B`), and `cwd`s match pre-boot.
4. Clean up test cards and `/root/data01-work`.

**PASS:** Checks 1 and 2 succeed.

---

## `DATA-02` — Cross-Revision Version Upgrade

**Goal:** Repeat `DATA-01` using an image built from a **different commit or
branch revision** to verify state-format compatibility and new `/usr`/`/etc`
assets without reinitializing user data.

**Steps:**
1. Record current `/usr/share/carddeck/skill/SKILL.md` checksum and current
   `/var/lib/carddeck/.key` SHA-256.
2. Perform the safe rootfs replacement from `DATA-01` using the newer revision's
   `rootfs.tar.gz` and reboot.
3. Verify after reboot:
   - **Check 1:** Upgraded `/usr` files (e.g., new binary features or skill
     guides) are visible.
   - **Check 2:** `/var/lib/carddeck/.key` SHA-256 is **unchanged** (existing
     encrypted `env.enc` files still decrypt cleanly) and user cards/files were
     not reinitialized.

**PASS:** Checks 1 and 2 succeed.

---

## `DATA-03` — Exported Environment Persistence, `unset` & Fresh Session Vars

**Goal:** Verify user-exported variables, modifications, and `unset` of
inherited baseline variables persist per card across reboot while volatile
session vars (`DISPLAY`, `XDG_RUNTIME_DIR`) stay fresh.

**Steps:**
1. Run an interactive bash card test directly via `card-run` on a temporary
   card ID (or inside a newly opened shell card via PTY):
   - Set `export CARD_TEST_A="alpha_123"`
   - Modify `export CARD_TEST_A="beta_456"`
   - Unset an inherited baseline variable (e.g., `unset MAIL` or `unset HISTSIZE`
     if exported, or export a baseline var before starting bash and `unset` it)
   - Trigger prompt hook so `card-env.bash` calls `card-run --save-env`.
2. Restart the card (or reboot) with a DIFFERENT volatile `DISPLAY=:99.0` (or
   after real reboot) and inspect the restored environment inside that card:
   - **Check 1:** `CARD_TEST_A` equals `beta_456`.
   - **Check 2:** The `unset` inherited variable remains unset (`[ -z "${VAR+x}" ]`).
   - **Check 3:** `DISPLAY` and `XDG_RUNTIME_DIR` reflect the **new** session,
     not stale saved values.
3. Clean up the temporary card.

**PASS:** Checks 1, 2, and 3 succeed.

---

## `DATA-04` — Encrypted Environment Storage & Tamper Rejection

**Goal:** Verify `0600` permissions, ChaCha20+HMAC-SHA256 ciphertext
confidentiality, and tamper rejection on the target machine.

**Steps:**
1. Inspect key and env file permissions on target:
   ```sh
   ls -la /var/lib/carddeck/.key
   find /var/lib/carddeck -name '*env.enc' -exec ls -la {} +
   ```
   - **Check 1:** `.key` is `32` bytes with mode `-rw-------` (`0600`); every
     `*env.enc` file has mode `-rw-------` (`0600`).
2. Copy one `env.enc` (or create a temp one with `card-run --save-env`) into
   `/tmp/env-tamper-test`, flip 1 byte inside the ciphertext, and run
   `card-run --load-env`:
   ```sh
   mkdir -p /tmp/env-tamper-test
   CARD_TEST_SECRET="super_secret_token_99" \
     CARDDECK_STATE_DIR=/tmp/env-tamper-test \
     card-run --save-env /tmp/env-tamper-test/env.enc
   grep -q "super_secret_token_99" /tmp/env-tamper-test/env.enc && echo "PLAINTEXT_LEAK!" || echo "ENCRYPTED_OK"
   # Flip 1 byte near end of file (MAC/ciphertext) and confirm load rejects it
   printf '\xff' | dd of=/tmp/env-tamper-test/env.enc bs=1 seek=40 conv=notrunc 2>/dev/null
   CARDDECK_STATE_DIR=/tmp/env-tamper-test \
     card-run --load-env /tmp/env-tamper-test/env.enc >/tmp/tamper.out 2>&1
   RC=$?
   echo "TAMPER_RC=$RC"
   rm -rf /tmp/env-tamper-test /tmp/tamper.out
   ```
   - **Check 2:** `ENCRYPTED_OK` printed (secret not in plaintext) and
     `TAMPER_RC` is non-zero (tampered blob rejected).

**PASS:** Checks 1 and 2 succeed.

---

## `DATA-05` — Foreground TUI Auto-Resume vs. Hint-Only CLI

**Goal:** Verify a TUI (`ICANON == 0`) dwelling `>= 15 s` auto-resumes across
PTY hangup / reboot with exact `argv`/`cwd`/`env`, while a short TUI or cooked
CLI only records a history hint and power commands are excluded.

**Steps:**
1. Open a shell card (`carddeck cards open --title CardDeck-ResTest -- /bin/bash -l`),
   note its card ID `RID`.
2. Inside that card (or via `CARDDECK_RESUME_DWELL_SEC=2` in an isolated
   `card-run` PTY test), run an interactive TUI (e.g., `vi /etc/motd` or `btop`)
   for `>= 16 s` (or `>= 3 s` with `CARDDECK_RESUME_DWELL_SEC=2`), then verify:
   ```sh
   cat "/var/lib/carddeck/cards/$RID/resume-mode"
   tr '\0' ' ' < "/var/lib/carddeck/cards/$RID/resume-argv"; echo
   ```
   - **Check 1:** `resume-mode` equals `auto` and `resume-argv` contains the
     exact TUI command and arguments.
3. Restart CardDeck (`S42carddeck restart` — delivers PTY `SIGHUP` on shutdown),
   wait 6 s, and verify:
   - **Check 2:** The TUI auto-resumed inside card `RID` (check `ps w` and
     `/run/user/0/carddeck-fg-$RID`).
4. In a second shell card, run a cooked-mode CLI command (e.g. `sleep 20`) and
   a short `< 5 s` TUI (`vi /etc/motd` then `:q` quickly):
   - **Check 3:** Neither produces `resume-mode=auto` (must be `hint` or
     cleared); rebooting/restarting never auto-executes them.
5. Verify power/shutdown commands (`reboot`, `poweroff`, `shutdown`, `halt`)
   are never saved as `resume-mode=auto`.
6. Close test cards cleanly.

**PASS:** Checks 1, 2, 3, and power-command exclusion succeed.

---

## `DATA-06` — Application-Owned Data Persistence

**Goal:** Verify real user app data (an edited text file and a Rime learned
dictionary entry) survives reboot / rootfs replacement.

**Steps:**
1. Create a file `/root/data06-editor.txt` with known content and touch/append
   a harmless test marker in `~/.local/share/fcitx5/rime/` (or verify existing
   `*.userdb` mtime/contents).
2. Reboot (or run `DATA-01` rootfs update).
3. Verify `/root/data06-editor.txt` and `~/.local/share/fcitx5/rime/` contents
   match byte-for-byte after reboot.
4. Remove `/root/data06-editor.txt` and any temporary marker.

**PASS:** Both files survive intact.

---

## `DATA-07` — Missing `cwd` & Storage Write-Failure Resilience

**Goal:** Verify `card-run` and `card-launcher` handle missing card `cwd`
directories and unreadable/partial state gracefully without crashing or wiping
the deck.

**Steps:**
1. Open a shell card in `/tmp/data07-gone`:
   ```sh
   mkdir -p /tmp/data07-gone
   carddeck cards open --title CardDeck-GoneCwd --cwd /tmp/data07-gone -- /bin/bash -l
   sleep 2
   rmdir /tmp/data07-gone
   ```
2. Restart CardDeck (`S42carddeck restart`) and wait 6 s:
   - **Check 1:** `CardDeck-GoneCwd` still starts cleanly (falling back to
     `/root` or `/`) without crashing `card-run` or dropping other cards from
     `deck`.
3. Verify atomic state saves never leave `.tmp` files behind under
   `/var/lib/carddeck/`:
   ```sh
   find /var/lib/carddeck -name '*.tmp*'
   ```
   - **Check 2:** Output is empty.
4. Close `CardDeck-GoneCwd` cleanly.

**PASS:** Checks 1 and 2 succeed.

---

## `DATA-08` — Ephemeral & Singleton Cards

**Goal:** Verify `persistent=false` cards disappear across reboot/restart and
`singleton=true` cards focus the existing card instead of opening duplicates.

**Steps:**
1. Define one ephemeral card and open the `carddeck-wifi` singleton card twice,
   counting persisted deck entries matching `singleton == carddeck-wifi` by ID:
   ```sh
   count_wifi() {
     for id in $(cat /var/lib/carddeck/deck); do
       [ "$(cat "/var/lib/carddeck/cards/$id/singleton" 2>/dev/null)" = "carddeck-wifi" ] && echo "$id"
     done | wc -l
   }
   carddeck defs define 99-eph --name EphTest --ephemeral -- /bin/bash -l
   carddeck wifi monitor
   sleep 2
   COUNT1=$(count_wifi)
   carddeck wifi monitor
   sleep 1
   COUNT2=$(count_wifi)
   echo "singleton_counts=$COUNT1,$COUNT2"
   ```
   - **Check 1:** `singleton_counts=1,1` (second launch focused the existing
     `CardDeck-WiFi` singleton card rather than spawning a duplicate).
2. Open the ephemeral card via `card-launcher --open --ephemeral --title
   CardDeck-Eph -- /bin/bash -l`, confirm it is NOT written to
   `/var/lib/carddeck/deck`, restart CardDeck, and confirm `CardDeck-Eph` did
   not return.
3. Remove temporary def: `carddeck defs remove 99-eph`.

**PASS:** Singleton dedup and ephemeral non-persistence both verified.
