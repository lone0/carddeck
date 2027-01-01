# 06 — Interactive Human-Guided Physical Hardware Script (`PHYS-01` .. `PHYS-06`)

**How to use this script (instructions for the AI Agent):**
These 6 cases test **physical-world interactions** that cannot be performed
purely over SSH. Run them **one step at a time** interactively with the human
operator sitting in front of the real physical machine (e.g., Lemote YeeLoong
8089):

1. Run the **Agent Setup** command over SSH first.
2. Send the **Prompt to Human** verbatim (clearly stating the exact physical
   action and question), then **WAIT** for the human's reply.
3. Immediately after the human replies, run the **Agent Verification** command
   (and screenshot capture where specified) to cross-check hardware telemetry
   against what the human observed.
4. Record `PASS` only when **both** the human observation AND the SSH telemetry
   match the Pass Criteria.

---

## `PHYS-01` — Physical Keyboard Matrix, `Fn` Keys & Live Chinese IME Typing (`TARGET-03`, `INT-04`)

1. **Agent Setup (SSH):**
   Open a fresh interactive shell card, record its ID, and focus it:
   ```sh
   XDG_RUNTIME_DIR=/run/user/0 DISPLAY=:0.0 carddeck cards open --ephemeral --title CardDeck-PhysKbd -- /bin/bash -l
   sleep 2
   PHYS_ID=$(for d in /var/lib/carddeck/cards/*; do
       [ -f "$d/title" ] && [ "$(cat "$d/title")" = "CardDeck-PhysKbd" ] && { basename "$d"; break; }
   done)
   test -n "$PHYS_ID"
   echo "PHYS_ID=$PHYS_ID"
   ```
2. **Prompt to Human:**
   > **Physical Action (`PHYS-01`):** Please type on the **physical laptop
   > keyboard** inside the open terminal card:
   > 1. Test card switching: press **`F9`** twice, then **`F8`** twice (and
   >    **`Alt+Tab`**). Does each switch smoothly with the 2-second OSD?
   > 2. Return to `CardDeck-PhysKbd`, type `echo abc123 !@#` and press Enter.
   >    Are all physical keys responsive with no stuck or missing characters?
   > 3. Press **`Ctrl+Space`** (or **`Ctrl+Shift`**) to enable Chinese Rime
   >    input, type `nihao`, pick `你好`, press Enter, then press **`Ctrl+Space`**
   >    to return to English. Did the candidate bar appear clearly and commit
   >    `你好` cleanly?
   > 4. Press **`Alt+Q`** to close `CardDeck-PhysKbd`. Did it close cleanly?
   >
   > Tell me the result of steps 1–4.
3. **Agent Verification (SSH):**
   ```sh
   (DISPLAY=:0.0 carddeck-wm slots | awk -v id="$PHYS_ID" '$1 == id {found=1} END {exit !found}' || test -d "/var/lib/carddeck/cards/$PHYS_ID") && echo "STILL_OPEN" || echo "CLOSED_OK"
   ```
   **PASS:** Human confirms all 4 physical keyboard/IME steps work cleanly and
   `CLOSED_OK` is verified over SSH.

---

## `PHYS-02` — Physical LCD Panel Quality, Scanout & Backlight (`TARGET-03`, `UPSTREAM-05`)

1. **Agent Setup (SSH):**
   Open `CardDeck-WiFi` (rich borders, colors, graphs) and focus it so the
   human has a full-screen high-contrast UI on the LCD panel:
   ```sh
   XDG_RUNTIME_DIR=/run/user/0 DISPLAY=:0.0 carddeck wifi monitor
   sleep 2
   ls -la /sys/class/backlight/* 2>/dev/null || true
   ```
2. **Prompt to Human:**
   > **Physical Action (`PHYS-02`):** Please look directly at the laptop's
   > **physical LCD screen** (showing `CARD-DECK: WIFI MONITOR`):
   > 1. Is the image razor-sharp edge-to-edge with no flicker, scanline tearing,
   >    color inversion, or dead/clipped right border?
   > 2. Press the laptop's **physical brightness down / up keys** (on YeeLoong:
   >    **`Fn + Left/Right`** or brightness keys). Does the LCD backlight dim
   >    and brighten smoothly without blacking out or freezing X11?
   >
   > Tell me what you observe.
3. **Agent Verification (SSH):**
   Read `/sys/class/backlight/*/actual_brightness` (if exposed) and
   verify zero new `Xorg` errors in `/tmp/Xorg.0.0.log` / `dmesg`.
   **PASS:** Human confirms clean physical display scanout and working
   backlight control with zero Xorg/kernel errors.

---

## `PHYS-03` — Audible Internal Speaker & Headphone Jack Switching (`TARGET-03`)

1. **Agent Setup (SSH):**
   Check ALSA playback device and mixer controls:
   ```sh
   aplay -l 2>/dev/null || cat /proc/asound/cards
   amixer scontrols 2>/dev/null || true
   ```
   *(If `speaker-test` or `aplay` is installed, prepare a 2-second 440 Hz tone
   or WAV sample; if neither audio utility is present in the minimal image,
   record `BLOCKED (no ALSA playback tool installed)` and report cleanly.)*
2. **Prompt to Human (Step A — Internal Speakers):**
   > **Physical Action (`PHYS-03A`):** Please unplug any headphones from the
   > laptop and tell me when ready — I will play a brief 2-second test tone on
   > the internal speakers.
   *(Once human confirms ready, run over SSH:)*
   ```sh
   speaker-test -t sine -f 440 -l 1 -p 200000 >/dev/null 2>&1 || true
   ```
   > Did you hear a clean ~440 Hz tone from the **internal speakers** without
   > static, stutter, or kernel freeze?
3. **Prompt to Human (Step B — Headphones, optional if user has headphones):**
   > **Physical Action (`PHYS-03B`):** Please plug headphones into the 3.5 mm
   > audio jack and tell me when ready so I can replay the test tone.
   *(Replay the same 2-second tone over SSH.)*
   > Did the internal speakers mute and the tone play cleanly in the
   > **headphones**?
4. **Agent Verification (SSH):**
   Check `dmesg | tail -n 10` for zero ALSA/DMA underrun panics or IRQ errors.
   **PASS:** Human confirms audible, clean output (and headphone switching if
   tested) with zero kernel errors.

---

## `PHYS-04` — Physical AC Unplug, Battery Discharge & Power Telemetry (`TARGET-03`)

1. **Agent Setup (SSH):**
   Read baseline power-supply state while plugged in:
   ```sh
   for p in /sys/class/power_supply/*; do
     echo "=== $p ==="
     grep . "$p/status" "$p/online" "$p/capacity" "$p/voltage_now" 2>/dev/null || true
   done
   ```
2. **Prompt to Human (Step A — Unplug AC):**
   > **Physical Action (`PHYS-04A`):** Please **unplug the AC power adapter**
   > from the laptop (only if a working battery is installed; keep it running
   > on battery for ~10 seconds) and tell me once unplugged.
3. **Agent Verification (Step A — SSH):**
   - **Check 1:** AC `online` transitions `1 -> 0` and battery `status`
     transitions to `Discharging` without power drop or unexpected shutdown.
4. **Prompt to Human (Step B — Replug AC):**
   > **Physical Action (`PHYS-04B`):** Please **plug the AC power adapter back
   > in** and tell me once reconnected.
5. **Agent Verification (Step B — SSH):**
   - **Check 2:** AC `online` returns to `1` and battery `status` returns to
     `Charging` / `Full`.
   **PASS:** Checks 1 and 2 succeed cleanly (or `BLOCKED` if no battery is
   installed).

---

## `PHYS-05` — Boot-Recovery / PMON Safety Readiness Before Kernel Flashing (`DATA-01`, `DATA-02`)

Run **before** any kernel (`vmlinuz`) or destructive rootfs update on a physical
YeeLoong 8089:

1. **Agent Setup (SSH):**
   Verify a known-good fallback kernel exists in `/boot` and print `/boot/boot.cfg`
   (or PMON boot entries):
   ```sh
   ls -lh /boot
   cat /boot/boot.cfg 2>/dev/null || true
   ```
2. **Prompt to Human:**
   > **Physical Readiness (`PHYS-05`):** Before I flash the new kernel/rootfs
   > and reboot:
   > 1. I confirmed a fallback boot entry exists in `/boot` (listed above).
   > 2. Are you physically at the machine and ready to hold **`Del` / `Tab`**
   >    (PMON boot menu) to select the fallback kernel if the new kernel fails
   >    to bring up SSH within 60 seconds?
   >
   > Reply **YES** to proceed with flashing and reboot, or **NO** to pause.
3. **Agent Verification:** Only proceed with `reboot` after explicit human
   confirmation; after reboot, verify SSH comes back and `uname -a` matches
   the new kernel.

**PASS:** Fallback entry verified, human confirmed physical recovery readiness,
and post-reboot SSH succeeded (or fallback cleanly recovered).

---

## `PHYS-06` — Physical Wi-Fi Hardware RFKill Switch (`WIFI-05`, `TARGET-03`)

**Prerequisites:** SSH connected over **wired Ethernet** (`enp0s7`) if you want
continuous SSH while toggling Wi-Fi off! (If SSH is over Wi-Fi, warn the human
that SSH will disconnect briefly until they switch Wi-Fi back ON.)

1. **Agent Setup (SSH):**
   Focus Slot `0` (`CardDeck-Launcher`) so the live `Network` row is visible
   on the laptop screen:
   ```sh
   DISPLAY=:0.0 ratpoison -c "select 0" 2>/dev/null || carddeck-wm focus-launcher
   rfkill list
   ```
2. **Prompt to Human (Step A — Turn Radio OFF):**
   > **Physical Action (`PHYS-06A`):** Please look at the laptop screen
   > (`CardDeck-Launcher`). Now flip the **physical wireless hardware switch**
   > (on YeeLoong 8089: press **`Fn + F5`** or toggle the hardware Wi-Fi
   > switch) to turn Wi-Fi **OFF**.
   >
   > Wait ~5 seconds (RTL8187's kernel GPIO switch polls every 5 s) and tell me:
   > 1. Did the wireless LED on the laptop turn OFF?
   > 2. Did the `Network :` line on screen change to red **`WiFi off (hardware rfkill)`** automatically without pressing any key?
3. **Agent Verification (Step A — SSH, if wired SSH is connected):**
   ```sh
   rfkill list
   grep . /sys/class/rfkill/rfkill*/hard 2>/dev/null
   dmesg | tail -n 5
   ```
   Capture `phys06-rfkill-off.png` (Primitive A) and verify red
   `WiFi off (hardware rfkill)` appears on Row 10.
4. **Prompt to Human (Step B — Turn Radio ON):**
   > **Physical Action (`PHYS-06B`):** Now toggle the **physical wireless
   > hardware switch** back **ON** (`Fn + F5`). Wait ~10 seconds and tell me:
   > 1. Did the wireless LED turn back ON?
   > 2. Did the `Network :` line automatically recover to green signal bars
   >    (`▂▄▆█ <SSID>`) and restore both IPv4 and IPv6 on `Address :`?
5. **Agent Verification (Step B — SSH):**
   ```sh
   rfkill list
   XDG_RUNTIME_DIR=/run/user/0 carddeck wifi status --json
   ```
   **PASS:** Hardware rfkill `Hard blocked: yes` → `no` observed in both kernel
   telemetry and live launcher screen, and Wi-Fi auto-reconnected cleanly.
