/*
 * Comprehensive verification suite for mips64r1_emu.ko on Loongson-2F.
 *
 * Tests all 10 emulated MIPS64r1 instructions (mul, madd, maddu, msub, msubu,
 * clz, clo, dclz, dclo, pref), edge cases (sign extension, 0, -1, $zero dest,
 * branch delay slots), and negative SIGILL boundaries (MIPS64r2 seb, MIPS-IV
 * 4-op madd.d, Loongson-3 gsldxc1).
 *
 * Build with the Loongson-2F cross-compiler:
 *   mips64el-buildroot-linux-gnu-gcc -O2 -march=loongson2f \
 *       -o test_mips64r1_emu test_mips64r1_emu.c
 */
#include <inttypes.h>
#include <limits.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static sigjmp_buf sigill_jmp;

static void on_sigill(int sig)
{
	(void)sig;
	siglongjmp(sigill_jmp, 1);
}

static int expect_sigill(const char *name, void (*fn)(void))
{
	if (sigsetjmp(sigill_jmp, 1) == 0) {
		fn();
		fprintf(stderr, "FAIL: %s did NOT trap with SIGILL!\n", name);
		return 1;
	}
	printf("PASS (negative SIGILL): %s\n", name);
	return 0;
}

static void illegal_mips64r2_seb(void)
{
	__asm__ __volatile__(".word 0x7c031420" ::: "$2", "$3");
}

static void illegal_mips4_4op_madd_d(void)
{
	__asm__ __volatile__(".word 0x4c462021" ::: "$f0", "$f2", "$f4", "$f6");
}

static void illegal_loongson3_gsldxc1(void)
{
	__asm__ __volatile__(".word 0xc8430001" ::: "memory");
}

static int64_t do_mul(int32_t a, int32_t b)
{
	int64_t res;
	__asm__ __volatile__(
		".set push\n"
		".set mips64\n"
		"mul %0, %1, %2\n"
		".set pop\n"
		: "=r"(res)
		: "r"((int64_t)a), "r"((int64_t)b));
	return res;
}

static uint64_t do_madd_family(int op, uint64_t init_hilo, uint32_t a, uint32_t b)
{
	uint64_t hi = (int64_t)(int32_t)(init_hilo >> 32);
	uint64_t lo = (int64_t)(int32_t)(init_hilo & 0xffffffffu);
	uint64_t out_hi, out_lo;

	switch (op) {
	case 0:
		__asm__ __volatile__(
			".set push\n.set mips64\n"
			"mthi %2\nmtlo %3\n"
			"madd %4, %5\n"
			"mfhi %0\nmflo %1\n"
			".set pop\n"
			: "=&r"(out_hi), "=&r"(out_lo)
			: "r"(hi), "r"(lo), "r"((int64_t)(int32_t)a), "r"((int64_t)(int32_t)b)
			: "hi", "lo");
		break;
	case 1:
		__asm__ __volatile__(
			".set push\n.set mips64\n"
			"mthi %2\nmtlo %3\n"
			"maddu %4, %5\n"
			"mfhi %0\nmflo %1\n"
			".set pop\n"
			: "=&r"(out_hi), "=&r"(out_lo)
			: "r"(hi), "r"(lo), "r"((uint64_t)a), "r"((uint64_t)b)
			: "hi", "lo");
		break;
	case 2:
		__asm__ __volatile__(
			".set push\n.set mips64\n"
			"mthi %2\nmtlo %3\n"
			"msub %4, %5\n"
			"mfhi %0\nmflo %1\n"
			".set pop\n"
			: "=&r"(out_hi), "=&r"(out_lo)
			: "r"(hi), "r"(lo), "r"((int64_t)(int32_t)a), "r"((int64_t)(int32_t)b)
			: "hi", "lo");
		break;
	default:
		__asm__ __volatile__(
			".set push\n.set mips64\n"
			"mthi %2\nmtlo %3\n"
			"msubu %4, %5\n"
			"mfhi %0\nmflo %1\n"
			".set pop\n"
			: "=&r"(out_hi), "=&r"(out_lo)
			: "r"(hi), "r"(lo), "r"((uint64_t)a), "r"((uint64_t)b)
			: "hi", "lo");
		break;
	}
	return ((out_hi & 0xffffffffULL) << 32) | (out_lo & 0xffffffffULL);
}

static uint64_t do_clz(uint32_t v)
{
	uint64_t res;
	__asm__ __volatile__(".set push\n.set mips64\nclz %0, %1\n.set pop\n"
			     : "=r"(res) : "r"((uint64_t)v));
	return res;
}

static uint64_t do_clo(uint32_t v)
{
	uint64_t res;
	__asm__ __volatile__(".set push\n.set mips64\nclo %0, %1\n.set pop\n"
			     : "=r"(res) : "r"((uint64_t)v));
	return res;
}

static uint64_t do_dclz(uint64_t v)
{
	uint64_t res;
	__asm__ __volatile__(".set push\n.set mips64\ndclz %0, %1\n.set pop\n"
			     : "=r"(res) : "r"(v));
	return res;
}

static uint64_t do_dclo(uint64_t v)
{
	uint64_t res;
	__asm__ __volatile__(".set push\n.set mips64\ndclo %0, %1\n.set pop\n"
			     : "=r"(res) : "r"(v));
	return res;
}

static int test_delay_slot_mul(int32_t cond, int32_t a, int32_t b, int64_t *prod_out)
{
	int taken = 0;
	int64_t cond_reg = cond;
	int64_t prod = 0;

	/*
	 * Put MIPS64r1 `mul cond_reg, a, b` directly in the branch delay slot
	 * of `bnez cond_reg, 1f`. Hardware semantics require `bnez` to evaluate
	 * `cond_reg` BEFORE the delay-slot `mul` overwrites `cond_reg`.
	 */
	__asm__ __volatile__(
		".set push\n"
		".set noreorder\n"
		".set mips64\n"
		"move %0, $zero\n"
		"bnez %1, 1f\n"
		"mul  %1, %2, %3\n"
		"b    2f\n"
		"nop\n"
		"1:\n"
		"li   %0, 1\n"
		"2:\n"
		".set pop\n"
		: "=&r"(taken), "+&r"(cond_reg)
		: "r"((int64_t)a), "r"((int64_t)b));

	*prod_out = cond_reg;
	return taken;
}

int main(void)
{
	int failures = 0;

	/* 1. mul (including negative sign extension and 32-bit overflow) */
	if (do_mul(6, 7) != 42 ||
	    do_mul(-12345, 6789) != -83810205LL ||
	    do_mul(0x40000000, 2) != -0x80000000LL ||
	    do_mul(INT32_MIN, 1) != (int64_t)INT32_MIN) {
		fprintf(stderr, "FAIL: mul mismatch\n");
		failures++;
	} else {
		printf("PASS: mul (positive, negative, 32-bit wrap sign-ext)\n");
	}

	/* $zero destination must remain zero */
	{
		int64_t z;
		__asm__ __volatile__(
			".set push\n.set mips64\n"
			"mul $zero, %1, %2\n"
			"move %0, $zero\n"
			".set pop\n"
			: "=r"(z) : "r"(99L), "r"(99L));
		if (z != 0) {
			fprintf(stderr, "FAIL: mul $zero modified $zero\n");
			failures++;
		} else {
			printf("PASS: mul $zero ignores write\n");
		}
	}

	/* 2. madd / maddu / msub / msubu */
	{
		uint64_t r0 = do_madd_family(0, 100ULL, (uint32_t)-10, 25);     /* 100 + (-250) = -150 */
		uint64_t r1 = do_madd_family(1, 0xffffffffULL, 0x10000000u, 16u); /* 0xffffffff + 0x100000000 */
		uint64_t r2 = do_madd_family(2, 50ULL, -10, 20);                /* 50 - (-200) = 250 */
		uint64_t r3 = do_madd_family(3, 0x100000005ULL, 0x10000000u, 16u); /* 5 */
		if ((int64_t)r0 != -150LL ||
		    r1 != 0x1ffffffffULL ||
		    (int64_t)r2 != 250LL ||
		    r3 != 5ULL) {
			fprintf(stderr, "FAIL: madd/maddu/msub/msubu mismatch: %" PRIx64 " %" PRIx64 " %" PRIx64 " %" PRIx64 "\n",
				r0, r1, r2, r3);
			failures++;
		} else {
			printf("PASS: madd / maddu / msub / msubu\n");
		}
	}

	/* 3. clz / clo / dclz / dclo */
	if (do_clz(0) != 32 || do_clz(0x80000000u) != 0 || do_clz(0x00100000u) != 11 ||
	    do_clo(0xffffffffu) != 32 || do_clo(0) != 0 || do_clo(0xfff00000u) != 12 ||
	    do_dclz(0) != 64 || do_dclz(1ULL << 63) != 0 || do_dclz(0x0001000000000000ULL) != 15 ||
	    do_dclo(~0ULL) != 64 || do_dclo(0) != 0 || do_dclo(0xffff800000000000ULL) != 17) {
		fprintf(stderr, "FAIL: clz/clo/dclz/dclo mismatch\n");
		failures++;
	} else {
		printf("PASS: clz / clo / dclz / dclo\n");
	}

	/* 4. pref & prefx (no-op hints) */
	{
		volatile uint64_t buf[8] = {0};
		unsigned long idx = 16;
		__asm__ __volatile__(
			".set push\n.set mips64\n"
			"pref  0, 0(%0)\n"
			"pref  1, 32(%0)\n"
			"prefx 0, %1(%0)\n"
			".set pop\n"
			:: "r"(buf), "r"(idx) : "memory");
		printf("PASS: pref & prefx\n");
	}

	/* 5. Branch delay slot ordering (taken and not-taken) */
	{
		int64_t p1 = 0, p2 = 0;
		int t1 = test_delay_slot_mul(0, 13, 17, &p1);   /* cond==0 -> NOT taken, yet prod=221 */
		int t2 = test_delay_slot_mul(1, 0, 17, &p2);    /* cond==1 -> TAKEN, yet prod=0 */
		if (t1 != 0 || p1 != 221 || t2 != 1 || p2 != 0) {
			fprintf(stderr, "FAIL: delay slot mul: t1=%d p1=%" PRId64 " t2=%d p2=%" PRId64 "\n",
				t1, p1, t2, p2);
			failures++;
		} else {
			printf("PASS: branch delay slot ordering (taken & not-taken)\n");
		}
	}

	/* 6. Negative tests: non-MIPS64r1 instructions MUST still trap SIGILL */
	{
		struct sigaction sa = {0};
		sa.sa_handler = on_sigill;
		sigemptyset(&sa.sa_mask);
		sigaction(SIGILL, &sa, NULL);

		failures += expect_sigill("MIPS64r2 seb", illegal_mips64r2_seb);
		failures += expect_sigill("MIPS-IV 4-op madd.d", illegal_mips4_4op_madd_d);
		failures += expect_sigill("Loongson-3 gsldxc1", illegal_loongson3_gsldxc1);
	}

	if (failures) {
		fprintf(stderr, "FAILED (%d failures)\n", failures);
		return 1;
	}
	printf("ALL MIPS64R1 EMULATION TESTS PASSED!\n");
	return 0;
}
