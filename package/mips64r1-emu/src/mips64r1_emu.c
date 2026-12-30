// SPDX-License-Identifier: GPL-2.0-only
/*
 * MIPS64r1 Reserved Instruction (DIE_RI) trap-and-emulate module for
 * MIPS-III / Loongson-2F processors.
 *
 * Emulates user-mode MIPS64r1 instructions absent from MIPS-III / Loongson-2F:
 *   - SPECIAL2 (0x1c): mul, madd, maddu, msub, msubu, clz, clo, dclz, dclo
 *   - PREF     (0x33): pref  (no-op hint)
 *   - COP1X    (0x13): prefx (funct 0x0f, indexed prefetch no-op hint)
 *
 * None of these opcodes collide with Loongson-2F's private SPECIAL2 .g
 * arithmetic (funct 0x10..0x17, 0x1c..0x1f) or 3-operand FMA (funct 0x18..0x1b).
 * MIPS64r2/r6 and non-hint MIPS-IV COP1X instructions are intentionally left
 * unemulated so they still raise SIGILL.
 */
#define pr_fmt(fmt) KBUILD_MODNAME ": " fmt

#include <linux/atomic.h>
#include <linux/kdebug.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/notifier.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>

#include <asm/branch.h>
#include <asm/inst.h>
#include <asm/ptrace.h>

static bool enabled = true;
module_param(enabled, bool, 0644);
MODULE_PARM_DESC(enabled, "Enable MIPS64r1 user-mode instruction emulation (default: true)");

enum emu_stat_id {
	STAT_MUL,
	STAT_MADD,
	STAT_MADDU,
	STAT_MSUB,
	STAT_MSUBU,
	STAT_CLZ,
	STAT_CLO,
	STAT_DCLZ,
	STAT_DCLO,
	STAT_PREF,
	STAT_PREFX,
	STAT_DELAY_SLOT,
	STAT_MAX,
};

static const char *const stat_names[STAT_MAX] = {
	[STAT_MUL]        = "mul",
	[STAT_MADD]       = "madd",
	[STAT_MADDU]      = "maddu",
	[STAT_MSUB]       = "msub",
	[STAT_MSUBU]      = "msubu",
	[STAT_CLZ]        = "clz",
	[STAT_CLO]        = "clo",
	[STAT_DCLZ]       = "dclz",
	[STAT_DCLO]       = "dclo",
	[STAT_PREF]       = "pref",
	[STAT_PREFX]      = "prefx",
	[STAT_DELAY_SLOT] = "delay_slot",
};

static atomic64_t emu_stats[STAT_MAX];
static struct proc_dir_entry *proc_entry;

enum writeback_kind {
	WB_NONE,
	WB_GPR,
	WB_HILO,
};

struct emu_result {
	enum writeback_kind wb;
	enum emu_stat_id stat;
	unsigned int rd;
	unsigned long val;
	unsigned long hi;
	unsigned long lo;
};

static bool decode_and_eval(const struct pt_regs *regs, u32 insn,
			    struct emu_result *out)
{
	unsigned int op    = (insn >> 26) & 0x3f;
	unsigned int rs    = (insn >> 21) & 0x1f;
	unsigned int rt    = (insn >> 16) & 0x1f;
	unsigned int rd    = (insn >> 11) & 0x1f;
	unsigned int shamt = (insn >> 6)  & 0x1f;
	unsigned int funct =  insn        & 0x3f;

	if (op == pref_op) {
		out->wb = WB_NONE;
		out->stat = STAT_PREF;
		return true;
	}

	if (op == cop1x_op && shamt == 0 && funct == 0x0f) {
		out->wb = WB_NONE;
		out->stat = STAT_PREFX;
		return true;
	}

	if (op != spec2_op || shamt != 0)
		return false;

	switch (funct) {
	case mul_op: {
		u32 a = (u32)regs->regs[rs];
		u32 b = (u32)regs->regs[rt];

		out->wb = WB_GPR;
		out->rd = rd;
		out->val = (unsigned long)(s64)(s32)(a * b);
		out->stat = STAT_MUL;
		return true;
	}
	case madd_op:
	case maddu_op:
	case msub_op:
	case msubu_op: {
		u64 acc, prod, res;

		if (rd != 0)
			return false;

		acc = ((u64)(u32)regs->hi << 32) | (u32)regs->lo;
		if (funct == madd_op || funct == msub_op) {
			s64 sprod = (s64)(s32)regs->regs[rs] *
				    (s64)(s32)regs->regs[rt];
			prod = (u64)sprod;
		} else {
			prod = (u64)(u32)regs->regs[rs] *
			       (u64)(u32)regs->regs[rt];
		}

		if (funct == madd_op || funct == maddu_op)
			res = acc + prod;
		else
			res = acc - prod;

		out->wb = WB_HILO;
		out->hi = (unsigned long)(s64)(s32)(res >> 32);
		out->lo = (unsigned long)(s64)(s32)(res & 0xffffffffULL);
		switch (funct) {
		case madd_op:  out->stat = STAT_MADD;  break;
		case maddu_op: out->stat = STAT_MADDU; break;
		case msub_op:  out->stat = STAT_MSUB;  break;
		default:       out->stat = STAT_MSUBU; break;
		}
		return true;
	}
	case clz_op:
	case clo_op: {
		u32 v;

		if (rt != rd)
			return false;

		v = (u32)regs->regs[rs];
		if (funct == clo_op)
			v = ~v;

		out->wb = WB_GPR;
		out->rd = rd;
		out->val = v ? (unsigned long)__builtin_clz(v) : 32UL;
		out->stat = (funct == clz_op) ? STAT_CLZ : STAT_CLO;
		return true;
	}
	case dclz_op:
	case dclo_op: {
		u64 v;

		if (rt != rd)
			return false;

		v = (u64)regs->regs[rs];
		if (funct == dclo_op)
			v = ~v;

		out->wb = WB_GPR;
		out->rd = rd;
		out->val = v ? (unsigned long)__builtin_clzll(v) : 64UL;
		out->stat = (funct == dclz_op) ? STAT_DCLZ : STAT_DCLO;
		return true;
	}
	default:
		return false;
	}
}

static int advance_epc(struct pt_regs *regs)
{
	union mips_instruction branch_insn;
	unsigned long epc = regs->cp0_epc;

	if (likely(!delay_slot(regs))) {
		regs->cp0_epc = epc + 4;
		return 0;
	}

	if (unlikely(epc & 3))
		return -EFAULT;

	if (unlikely(get_user(branch_insn.word, (u32 __user *)epc)))
		return -EFAULT;

	atomic64_inc(&emu_stats[STAT_DELAY_SLOT]);
	return __compute_return_epc_for_insn(regs, branch_insn);
}

static int mips64r1_ri_notifier(struct notifier_block *nb,
				unsigned long val, void *data)
{
	struct die_args *args = data;
	struct pt_regs *regs;
	struct emu_result res;
	unsigned long epc;
	u32 insn;

	if (val != DIE_RI || !READ_ONCE(enabled))
		return NOTIFY_DONE;

	regs = args->regs;
	if (!user_mode(regs) || get_isa16_mode(regs->cp0_epc))
		return NOTIFY_DONE;

	epc = exception_epc(regs);
	if (unlikely(epc & 3))
		return NOTIFY_DONE;

	if (unlikely(get_user(insn, (u32 __user *)epc)))
		return NOTIFY_DONE;

	if (!decode_and_eval(regs, insn, &res))
		return NOTIFY_DONE;

	/*
	 * Advance EPC (evaluating any preceding branch using pre-delay-slot
	 * register values) before committing the emulated result.
	 */
	if (unlikely(advance_epc(regs) < 0))
		return NOTIFY_DONE;

	switch (res.wb) {
	case WB_GPR:
		if (res.rd != 0)
			regs->regs[res.rd] = res.val;
		break;
	case WB_HILO:
		regs->hi = res.hi;
		regs->lo = res.lo;
		break;
	case WB_NONE:
		break;
	}

	atomic64_inc(&emu_stats[res.stat]);
	return NOTIFY_STOP;
}

static struct notifier_block mips64r1_nb = {
	.notifier_call = mips64r1_ri_notifier,
	.priority = 10,
};

static int mips64r1_emu_proc_show(struct seq_file *m, void *v)
{
	u64 total = 0;
	int i;

	seq_printf(m, "enabled: %d\n", READ_ONCE(enabled) ? 1 : 0);
	for (i = 0; i < STAT_DELAY_SLOT; i++) {
		u64 c = atomic64_read(&emu_stats[i]);

		total += c;
		seq_printf(m, "%-12s %llu\n", stat_names[i], c);
	}
	seq_printf(m, "%-12s %llu\n", "total", total);
	seq_printf(m, "%-12s %llu\n", stat_names[STAT_DELAY_SLOT],
		   (u64)atomic64_read(&emu_stats[STAT_DELAY_SLOT]));
	return 0;
}

static int __init mips64r1_emu_init(void)
{
	int ret;

	ret = register_die_notifier(&mips64r1_nb);
	if (ret)
		return ret;

	proc_entry = proc_create_single("mips64r1_emu", 0444, NULL,
					mips64r1_emu_proc_show);
	pr_info("loaded (MIPS64r1 user-mode RI emulation %s)\n",
		enabled ? "enabled" : "disabled");
	return 0;
}

static void __exit mips64r1_emu_exit(void)
{
	if (proc_entry)
		proc_remove(proc_entry);
	unregister_die_notifier(&mips64r1_nb);
	pr_info("unloaded\n");
}

module_init(mips64r1_emu_init);
module_exit(mips64r1_emu_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Zhen XIN <lone.zen6@gmail.com>");
MODULE_DESCRIPTION("MIPS64r1 user-mode instruction trap-and-emulate for Loongson-2F");
