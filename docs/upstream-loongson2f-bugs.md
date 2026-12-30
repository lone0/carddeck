# Upstream Loongson-2F Bug Tracking

Running Linux `6.18` LTS on physical **Lemote YeeLoong 8089** hardware (MIPS64el Loongson-2F + AMD CS5536) and building an offline **QEMU `11.0.0`** (`-cpu Loongson-2F`) development runner uncovered five real upstream bugs in **Linux** and **QEMU**.

Every patch file carries a self-contained commit message explaining the failure, root cause, and fix. This document tracks those five upstream Loongson-2F bugs, their verification proof, and upstream submission status.

---

## Summary Table

| # | Upstream | Component | Bug | Patch | Upstream Status |
| --- | --- | --- | --- | --- | --- |
| 1 | Linux `6.18` | `arch/mips/include/asm/mach-loongson2ef/loongson.h` | `LOONGSON_CHIPCFG` points at read-only boot flash (`0x1fc00180`) instead of `0x1fe00180` | [`0003-mips-loongson2ef-fix-chipcfg-register-address.patch`](../board/carddeck/yeeloong-8089/patches/linux/0003-mips-loongson2ef-fix-chipcfg-register-address.patch) | Verified on YeeLoong 8089 · Not yet submitted |
| 2 | Linux `6.18` | `drivers/cpufreq/loongson2_cpufreq.c` | `cpufreq_generic_get` fails (`policy->clk` unset), blocking DVFS and `loongson2_cpu_wait()` | [`0001-cpufreq-loongson2-implement-get-from-chipcfg.patch`](../board/carddeck/yeeloong-8089/patches/linux/0001-cpufreq-loongson2-implement-get-from-chipcfg.patch) | Verified on YeeLoong 8089 · Not yet submitted |
| 3 | Linux `6.18` | `arch/mips/loongson2ef/common/cs5536/cs5536_mfgpt.c` | `setup_mfgpt0_timer()` overwrites `MFGPT_IRQ` and `PIC_ZSEL_LOW`, clobbering PMON Z-bus IRQ routes | [`0002-mips-loongson2ef-preserve-cs5536-pic-zsel-in-mfgpt.patch`](../board/carddeck/yeeloong-8089/patches/linux/0002-mips-loongson2ef-preserve-cs5536-pic-zsel-in-mfgpt.patch) | Verified on YeeLoong 8089 · Not yet submitted |
| 4 | Linux `6.18` | `drivers/ata/pata_amd.c` | Unmasked CS5536 IDE IRQ 14 fires 100k spurious interrupts (`nobody cared!`) while port is frozen | [`0004-ata-pata_amd-mask-cs5536-irq-while-frozen-on-lemote2f.patch`](../board/carddeck/yeeloong-8089/patches/linux/0004-ata-pata_amd-mask-cs5536-irq-while-frozen-on-lemote2f.patch) | Verified on YeeLoong 8089 · Not yet submitted |
| 5 | QEMU `11.0.0` | `target/mips/tcg/loong_translate.c` | `gen_lext_MOD_G()` zero-extends signed 32-bit `mod.g`; Loongson-2F `.g` ops and 3-op FMA not wired for `INSN_LOONGSON2F` | [`0001-target-mips-loongson2f-arithmetic-and-fma.patch`](../board/carddeck/qemu-loongson2f/patches/qemu/0001-target-mips-loongson2f-arithmetic-and-fma.patch) | Verified in QEMU Loongson-2F · Not yet submitted |

---

## Linux `6.18` Kernel Bugs

### 1. Wrong `LOONGSON_CHIPCFG` physical address (`0x1fc00180` vs `0x1fe00180`)
- **Patch:** [`board/carddeck/yeeloong-8089/patches/linux/0003-mips-loongson2ef-fix-chipcfg-register-address.patch`](../board/carddeck/yeeloong-8089/patches/linux/0003-mips-loongson2ef-fix-chipcfg-register-address.patch)
- **Symptom:** Enabling `loongson2_cpufreq` and hardware wait mode failed to scale frequency/sleep properly and corrupted `loops_per_jiffy`/BogoMIPS by 16× because reads returned `0x00000000`.
- **Root Cause:** `arch/mips/include/asm/mach-loongson2ef/loongson.h` defined `LOONGSON_CHIPCFG` as `TO_UNCAC(0x1fc00180)`, which maps into the read-only PMON boot flash ROM window. On Loongson-2F, `CHIPCFG0` (frequency divider bits `[2:0]` and hardware Wait Mode) lives in the internal register block at `0x1fe00180` (`LOONGSON_REG_BASE + 0x180`).
- **Fix:** Point `LOONGSON_CHIPCFG` to `TO_UNCAC(0x1fe00180)`.
- **Verification (physical Lemote YeeLoong 8089, Loongson-2F V0.3):**
  - `0x1fc00180` reads `0x00000000`
  - `0x1fe00180` reads `0x00000517` (bits `[2:0] = 7` = `8/8` full clock)

### 2. `loongson2_cpufreq` fails `->get()` and aborts DVFS + hardware idle registration
- **Patch:** [`board/carddeck/yeeloong-8089/patches/linux/0001-cpufreq-loongson2-implement-get-from-chipcfg.patch`](../board/carddeck/yeeloong-8089/patches/linux/0001-cpufreq-loongson2-implement-get-from-chipcfg.patch)
- **Symptom:** Boot logs `cpufreq: cpufreq_policy_online: ->get() failed` and aborts `loongson2_cpufreq` registration before enabling DVFS (200–800 MHz) or `loongson2_cpu_wait()`.
- **Root Cause:** `loongson2_cpufreq_driver` set `.get = cpufreq_generic_get`, which requires `policy->clk`. After `arch/mips/loongson2ef/lemote-2f/clock.c` moved away from the legacy MIPS `clk` API, `loongson2_cpufreq_cpu_init()` stopped populating `policy->clk`.
- **Fix:** Implement `loongson2_cpufreq_get()` directly from the active `LOONGSON_CHIPCFG` divider bits (`0..7 -> (div + 1) / 8` of `cpu_clock_freq`), matching `loongson2_cpu_set_rate()`.
- **Verification:** `loongson2_cpufreq` registers cleanly on YeeLoong 8089, exposing real DVFS scaling and activating `loongson2_cpu_wait()`.

### 3. `cs5536_mfgpt` clobbers CS5536 Z-bus interrupt routing registers
- **Patch:** [`board/carddeck/yeeloong-8089/patches/linux/0002-mips-loongson2ef-preserve-cs5536-pic-zsel-in-mfgpt.patch`](../board/carddeck/yeeloong-8089/patches/linux/0002-mips-loongson2ef-preserve-cs5536-pic-zsel-in-mfgpt.patch)
- **Symptom:** Enabling `CONFIG_CS5536_MFGPT` (needed as a DVFS-invariant clocksource under `loongson2_cpufreq`) broke PMON-initialized CS5536 southbridge interrupt routing during boot.
- **Root Cause:** `setup_mfgpt0_timer()` wrote raw constants (`0x100` and `0x50000`) to `DIVIL_MSR_REG(MFGPT_IRQ)` and `DIVIL_MSR_REG(PIC_ZSEL_LOW)`, wiping all other CS5536 Z-bus interrupt routing fields configured by PMON.
- **Fix:** Read-modify-write `MFGPT_IRQ` (`lo | 0x100`) and update only bits `19:16` (`Z4 -> CS5536_MFGPT_INTR`) of `PIC_ZSEL_LOW`, matching `cs5536_ohci.c`, `cs5536_acc.c`, and `cs5536_isa.c`.

### 4. `pata_amd` CS5536 IDE IRQ 14 storm while port is frozen on Lemote 2F
- **Patch:** [`board/carddeck/yeeloong-8089/patches/linux/0004-ata-pata_amd-mask-cs5536-irq-while-frozen-on-lemote2f.patch`](../board/carddeck/yeeloong-8089/patches/linux/0004-ata-pata_amd-mask-cs5536-irq-while-frozen-on-lemote2f.patch)
- **Symptom:** With `CONFIG_CS5536_MFGPT` periodic ticking enabled on YeeLoong 8089, boot hit `irq 14: nobody cared! / Disabling IRQ #14` after 100,000 spurious interrupts on `pata_amd`.
- **Root Cause:** Asserting `ATA_NIEN` in `ata_sff_freeze()` (or before initial port thaw) leaves the ATA drive's `INTRQ` line floating high on the CS5536 IDE bus (Slave i8259A IRR bit 6 = `0x40`) with `AltStatus=0x50` and `BMDMA status=0x00`. Because `ata_pci_bmdma_init_one()` requests IRQ 14 before `ata_sff_thaw()` clears `ATA_NIEN`, IRQ 14 fires continuously.
- **Fix:** Under `CONFIG_LEMOTE_MACH2F`, mark CS5536 legacy IRQ 14/15 with `IRQ_NOAUTOEN` before `ata_pci_bmdma_init_one()`, keep them masked across `cs5536_freeze()`, and unmask in `cs5536_thaw()` once `ata_sff_thaw()` clears `ATA_NIEN` so the drive actively pulls `INTRQ` low.

---

## QEMU `11.0.0` Bugs

### 5. Signed `mod.g` zero-extension bug & missing Loongson-2F `.g` / 3-operand FMA instructions
- **Patch:** [`board/carddeck/qemu-loongson2f/patches/qemu/0001-target-mips-loongson2f-arithmetic-and-fma.patch`](../board/carddeck/qemu-loongson2f/patches/qemu/0001-target-mips-loongson2f-arithmetic-and-fma.patch)
- **Symptom:** `-march=loongson2f` binaries crashed with `SIGILL` under `qemu-system-mips64el -cpu Loongson-2F`, and signed 32-bit `mod.g` produced wrong results for negative operands.
- **Root Cause:**
  1. `gen_lext_MOD_G()` in `target/mips/tcg/loong_translate.c` used `tcg_gen_ext32u_tl()` (unsigned zero-extension) instead of `tcg_gen_ext32s_tl()` (signed sign-extension, unlike sibling `gen_lext_DIV_G()`).
  2. `decode_loong_ext()` (SPECIAL2 `.g` integer ops) and Loongson-2F's private 3-operand FP multiply-add/sub (`madd`/`msub`/`nmadd`/`nmsub` for `.s`/`.d`/`.ps` under `SPECIAL2` `0x1c`, `func 0x18..0x1b`) were not enabled for `INSN_LOONGSON2F`.
- **Fix:** Switch `gen_lext_MOD_G()` to `tcg_gen_ext32s_tl()`, enable `decode_loong_ext()`, and add `decode_loongson2f_fma()` strictly for `INSN_LOONGSON2F` (without falsely enabling MIPS-IV or Loongson-3 `ASE_LEXT`).
- **Verification:** [`board/carddeck/qemu-loongson2f/tests/test_loongson2f_isa.c`](../board/carddeck/qemu-loongson2f/tests/test_loongson2f_isa.c) passes all 12 `.g` integer ops (including signed negative `mod.g`), all 8 3-operand FMA ops, and all 3 negative `SIGILL` checks (`MIPS64r2 seb`, `MIPS-IV 4-op madd.d`, `Loongson-3 gsldxc1`).
