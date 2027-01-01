# 05 — Agent Playbook: Upstream Bug-Fix Guards & Physical Hardware SSH Checks

**Scope:** Strict automated regression guards for all upstream kernel / X.Org /
ISA bug fixes (`UPSTREAM-01` .. `UPSTREAM-06`) plus remote SSH hardware
validation (`TARGET-01` .. `TARGET-03`).

**Prerequisites:** Complete `00-setup-and-primitives.md`. All commands below run
over SSH on the real physical machine (primarily **Lemote YeeLoong 8089**,
Loongson-2F + CS5536 + SM712 + RTL8187B, except `TARGET-01` which runs on the
Buildroot build host).

---

## Strict Upstream Bug-Fix Guards (`UPSTREAM-01` .. `UPSTREAM-06`)

> **Zero-tolerance rule:** Any failure in `UPSTREAM-01` .. `UPSTREAM-06` is an
> immediate **RELEASE BLOCKER**. Do not waive or downgrade these checks.

### `UPSTREAM-01` — Linux 6.18 `LOONGSON_CHIPCFG` Register Address (`0x1fe00180`)

**Bug guarded:** Upstream `loongson.h` pointed `LOONGSON_CHIPCFG` at read-only
boot flash `0x1fc00180` instead of `0x1fe00180`, returning `0x00000000`,
corrupting `BogoMIPS` 16×, and breaking hardware wait-mode idle and DVFS.

**Steps (on YeeLoong 8089 over SSH):**
```sh
grep -E 'cpu model|BogoMIPS|wait instruction' /proc/cpuinfo
cat /sys/devices/system/cpu/cpu0/cpufreq/stats/trans_table 2>/dev/null || true
cat /sys/devices/system/cpu/cpu0/cpufreq/stats/total_trans 2>/dev/null || true
```

**Strict PASS criteria:**
1. `wait instruction` equals `yes`.
2. `BogoMIPS` is in the valid 800 MHz Loongson-2F range (`450.0` .. `600.0`,
   typically `~528.38` — **FAIL** if `< 100` or `> 1500`).
3. `total_trans` exists and is `> 0` (proving live hardware clock-divider
   writes to `0x1fe00180`).

---

### `UPSTREAM-02` — Linux 6.18 `loongson2_cpufreq` `->get()` Implementation

**Bug guarded:** Upstream `loongson2_cpufreq` used `cpufreq_generic_get` with
unset `policy->clk`, logging `cpufreq_policy_online: ->get() failed` and
aborting DVFS + `loongson2_cpu_wait()`.

**Steps (on YeeLoong 8089 over SSH):**
```sh
dmesg | grep -i 'cpufreq' || true
cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_driver
cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_available_frequencies
cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor
IDLE_F=$(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq)
# Brief 2-second CPU burst to force frequency ramp-up
awk 'BEGIN{for(i=0;i<1500000;i++) x+=i}' &
BURST_PID=$!
sleep 0.6
LOAD_F=$(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq)
wait "$BURST_PID"
sleep 2
AFTER_F=$(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq)
echo "idle=${IDLE_F} load=${LOAD_F} after=${AFTER_F}"
```

**Strict PASS criteria:**
1. **Zero** occurrences of `->get() failed` in `dmesg`.
2. `scaling_driver` equals `loongson2`.
3. `LOAD_F` reaches top speed (`~796000`–`800000` kHz) under load and scales
   down (`IDLE_F < LOAD_F` or `AFTER_F < LOAD_F`, e.g., `~199000`–`398000` kHz)
   when idle under `ondemand` governor.

---

### `UPSTREAM-03` — Linux 6.18 `cs5536_mfgpt` RMW Interrupt Routing Preservation

**Bug guarded:** Upstream `setup_mfgpt0_timer()` wrote raw constants to
`MFGPT_IRQ` and `PIC_ZSEL_LOW`, clobbering PMON-configured CS5536 southbridge
IRQ routes (USB, audio, IDE, EC).

**Steps (on YeeLoong 8089 over SSH):**
```sh
cat /sys/devices/system/clocksource/clocksource0/current_clocksource
# Measure 10-second guest sleep against host wall clock while triggering DVFS
T_HOST_0=$(date +%s)  # Record on host BEFORE ssh sleep 10
```
Run on YeeLoong:
```sh
T0=$(date +%s)
(awk 'BEGIN{for(i=0;i<800000;i++) x+=i}' >/dev/null 2>&1) &
sleep 10
T1=$(date +%s)
echo "guest_elapsed=$((T1 - T0))s"
cat /proc/interrupts | grep -iE 'mfgpt|ohci|ehci|pata|ide|cs5535'
```

**Strict PASS criteria:**
1. `current_clocksource` equals `mfgpt`.
2. `guest_elapsed` equals `10` s (`±1 s` vs. host wall clock even across DVFS
   frequency changes — proves DVFS-invariant timekeeping).
3. CS5536 USB (`ohci`/`ehci`), IDE (`pata_amd`), and audio interrupts appear
   active in `/proc/interrupts` (PMON routes preserved).

---

### `UPSTREAM-04` — Linux 6.18 `pata_amd` CS5536 IDE IRQ 14 Mask While Frozen

**Bug guarded:** Floating IDE `INTRQ` while `ATA_NIEN` was asserted under
`CS5536_MFGPT` triggered 100,000 spurious interrupts (`irq 14: nobody cared! /
Disabling IRQ #14`).

**Steps (on YeeLoong 8089 over SSH):**
```sh
dmesg | grep -iE 'nobody cared|Disabling IRQ|irq 14|ata1'
grep -w '14:' /proc/interrupts
# 16 MiB disk write + sync + read-back SHA-256 verification
dd if=/dev/urandom of=/tmp/ide-stress.bin bs=1M count=16 2>/dev/null
SHA1=$(sha256sum /tmp/ide-stress.bin | awk '{print $1}')
sync
echo 3 > /proc/sys/vm/drop_caches
SHA2=$(sha256sum /tmp/ide-stress.bin | awk '{print $1}')
rm -f /tmp/ide-stress.bin
echo "sha_match=$(test "$SHA1" = "$SHA2" && echo YES || echo NO)"
dmesg | grep -iE 'nobody cared|Disabling IRQ' || echo "ZERO_IRQ_STORMS"
```

**Strict PASS criteria:**
1. **Zero** `nobody cared!` or `Disabling IRQ` lines in `dmesg` before AND
   after disk I/O stress (`ZERO_IRQ_STORMS`).
2. `sha_match=YES` (bit-exact disk read-back after cache drop).
3. `/proc/interrupts` line `14:` shows clean DMA interrupt increments (no
   runaway 100k+ spike).

---

### `UPSTREAM-05` — X.Org `xf86-video-siliconmotion` MIPS VGAHW/MMIO (No PIO)

**Bug guarded:** Legacy MIPS port-I/O calls in `xf86-video-siliconmotion`
faulted on MIPS64 Loongson-2F; MMIO + VGAHW patch + `SMI_GEReset = 0` enables
stable 2D EXA acceleration on SM712.

**Steps (on YeeLoong 8089 over SSH):**
```sh
grep -iE 'siliconmotion|EXA|SMI|EE|WW|MMIO|1024x600' /tmp/Xorg.0.0.log /var/log/Xorg.0.0.log 2>/dev/null | head -n 40
dmesg | grep -iE 'sigbus|sigsegv|Xorg|siliconmotion' || echo "ZERO_XORG_FAULTS"
```
Capture a live `1024×600` screenshot (`upstream05-xorg.png`, Primitive A) and
inspect with vision.

**Strict PASS criteria:**
1. `Xorg` log confirms `siliconmotion` loaded with EXA acceleration and native
   `1024×600` mode, with zero `(EE)` fatal errors.
2. `ZERO_XORG_FAULTS` printed.
3. Screenshot shows clean `1024×600` rendering with zero tearing/garbage blocks.

---

### `UPSTREAM-06` — Loongson-2F ISA Parity (`mod.g` Sign-Extension, `.g` Ops, 3-op FMA)

**Bug guarded:** Upstream QEMU `gen_lext_MOD_G()` zero-extended signed 32-bit
`mod.g`, and Loongson-2F `.g` integer ops + private 3-op FMA were missing for
`INSN_LOONGSON2F`.

**Steps:**
Cross-compile `board/carddeck/qemu-loongson2f/tests/test_loongson2f_isa.c` with
the target `-march=loongson2f` toolchain, copy to `/tmp/test_loongson2f_isa` on
real YeeLoong 8089 (and any patched runner under test), execute, and remove:
```sh
chmod +x /tmp/test_loongson2f_isa
/tmp/test_loongson2f_isa
rm -f /tmp/test_loongson2f_isa
```

**Strict PASS criteria:**
- Exit code `0`: all 12 `.g` integer ops (including signed negative `mod.g`),
  all 8 3-operand FMA ops, and all 3 negative `SIGILL` probes (`MIPS64r2 seb`,
  `MIPS-IV 4-op madd.d`, `Loongson-3 gsldxc1`) pass.

---

## Build & Target SSH Checks (`TARGET-01` .. `TARGET-03`)

### `TARGET-01` — Defconfig Resolution & Overlay Layering (Build Host)

Run on the Buildroot build host (isolated `/tmp/check-*` dirs):
```sh
make -C "$BUILDROOT" O=/tmp/check-x86 BR2_EXTERNAL="$REPO" carddeck_x86_64_defconfig
make -C "$BUILDROOT" O=/tmp/check-yl  BR2_EXTERNAL="$REPO" carddeck_yeeloong_8089_defconfig
grep -E 'BR2_INIT_SYSTEMD=y|BR2_PACKAGE_MESA3D=y' /tmp/check-yl/.config && echo "LEAK_DETECTED!" || echo "NO_LEAK_OK"
rm -rf /tmp/check-x86 /tmp/check-yl
```
**PASS:** Both defconfigs resolve cleanly with zero legacy-symbol errors and
`NO_LEAK_OK` on YeeLoong.

---

### `TARGET-02` — MIPS64r1 Kernel Emulation (`mips64r1_emu.ko`) on Loongson-2F

**Steps (on YeeLoong 8089 over SSH):**
```sh
lsmod | grep mips64r1_emu
cat /proc/mips64r1_emu
cat /sys/module/mips64r1_emu/parameters/enabled
```
Cross-compile `package/mips64r1-emu/tests/test_mips64r1_emu.c` and
`test_real_mips64r1.c` with `-march=mips64 -O2`, upload to `/tmp/`, run both,
and inspect `/proc/mips64r1_emu` counter deltas (then delete `/tmp/test_*`):
- **Check 1:** Module is loaded (`enabled == Y`), both test binaries exit `0`
  (covering `SPECIAL2` ops, `PREF`/`prefx`, branch delay slots, and `SIGILL` on
  MIPS64r2/Loongson-3), and `/proc/mips64r1_emu` counters increment cleanly.
- **Check 2:** Temporarily toggle `echo 0 > /sys/module/mips64r1_emu/parameters/enabled`,
  verify a MIPS64r1 `clz`/`mul` binary raises `SIGILL`, then immediately restore
  `echo 1 > /sys/module/mips64r1_emu/parameters/enabled`.

**PASS:** Checks 1 and 2 succeed.

---

### `TARGET-03` — Physical YeeLoong 8089 Hardware Telemetry (SSH-Automatable Half)

Run over SSH on YeeLoong 8089:
```sh
echo "=== Memory ==="; free -m
echo "=== Disk ==="; df -h /
echo "=== Wi-Fi ==="; ip -o link show | grep wlp; rfkill list
echo "=== Audio ==="; cat /proc/asound/cards 2>/dev/null || true; aplay -l 2>/dev/null || true
echo "=== Battery/AC ==="; for p in /sys/class/power_supply/*; do echo "--- $p ---"; grep . "$p"/* 2>/dev/null || true; done
echo "=== Idle CPU (5s) ==="
read -r _ u1 n1 s1 i1 w1 q1 sq1 _ < /proc/stat
sleep 5
read -r _ u2 n2 s2 i2 w2 q2 sq2 _ < /proc/stat
tot=$(( (u2-u1)+(n2-n1)+(s2-s1)+(i2-i1)+(w2-w1)+(q2-q1)+(sq2-sq1) ))
busy=$(( tot - (i2-i1) - (w2-w1) ))
echo "busy_pct=$(( busy * 100 / (tot > 0 ? tot : 1) ))%"
```

**PASS criteria:**
1. RAM detected (`~1004 MiB` total), rootfs healthy with free space.
2. `wlp0s14f5u4` (RTL8187B) present and unblocked.
3. ALSA sound card detected (`CS5535 Audio` / equivalent) with zero kernel errors.
4. Power-supply sysfs reports valid AC/battery telemetry (if battery installed).
5. Settled idle CPU (`busy_pct`) is `< 3%` (with CardDeck running and launcher
   unfocused).

*(For the physical human-in-the-loop half of `TARGET-03` — hardware rfkill
switch, physical keyboard, LCD panel eye check, audible speaker/headphone check,
and AC unplug — proceed to `06-physical-human-guided.md`.)*
