/*
 * Positive and negative Loongson-2F ISA test suite for QEMU (-cpu Loongson-2F).
 *
 * Build with the Loongson-2F cross-compiler:
 *   mips64el-buildroot-linux-gnu-gcc -O2 -march=loongson2f \
 *       -o test_loongson2f_isa test_loongson2f_isa.c
 */
#include <math.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static sigjmp_buf sigill_jmp;
static volatile sig_atomic_t got_sigill;

static void on_sigill(int sig)
{
	(void)sig;
	got_sigill = 1;
	siglongjmp(sigill_jmp, 1);
}

static int expect_sigill(const char *name, void (*fn)(void))
{
	got_sigill = 0;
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
	/* seb $2, $3 (0x7c031420) - MIPS32r2/MIPS64r2 only, NOT Loongson-2F */
	__asm__ __volatile__(".word 0x7c031420" ::: "$2", "$3");
}

static void illegal_mips4_4op_madd_d(void)
{
	/* MIPS-IV 4-operand madd.d $f0, $f2, $f4, $f6 (COP1X 0x4c462021) */
	__asm__ __volatile__(".word 0x4c462021" ::: "$f0", "$f2", "$f4", "$f6");
}

static void illegal_loongson3_gsldxc1(void)
{
	/* Loongson-3 ASE_LEXT gsldxc1 (0xc8430001) - NOT Loongson-2F */
	__asm__ __volatile__(".word 0xc8430001" ::: "memory");
}

int main(void)
{
	int failures = 0;

	/* 1. Positive tests: Loongson-2F .g integer arithmetic */
	{
		int32_t a = -12345, b = 67, q = 0, r = 0, p = 0;
		uint32_t ua = 1000000u, ub = 97u, uq = 0, ur = 0, up = 0;
		int64_t da = -100000000000LL, db = 997LL, dq = 0, dr = 0, dp = 0;
		uint64_t dua = 500000000000ULL, dub = 1009ULL, duq = 0, dur = 0, dup = 0;

		__asm__("mult.g  %0, %1, %2" : "=r"(p) : "r"(a), "r"(b));
		__asm__("div.g   %0, %1, %2" : "=r"(q) : "r"(a), "r"(b));
		__asm__("mod.g   %0, %1, %2" : "=r"(r) : "r"(a), "r"(b));
		__asm__("multu.g %0, %1, %2" : "=r"(up) : "r"(ua), "r"(ub));
		__asm__("divu.g  %0, %1, %2" : "=r"(uq) : "r"(ua), "r"(ub));
		__asm__("modu.g  %0, %1, %2" : "=r"(ur) : "r"(ua), "r"(ub));

		__asm__("dmult.g  %0, %1, %2" : "=r"(dp) : "r"(da), "r"(db));
		__asm__("ddiv.g   %0, %1, %2" : "=r"(dq) : "r"(da), "r"(db));
		__asm__("dmod.g   %0, %1, %2" : "=r"(dr) : "r"(da), "r"(db));
		__asm__("dmultu.g %0, %1, %2" : "=r"(dup) : "r"(dua), "r"(dub));
		__asm__("ddivu.g  %0, %1, %2" : "=r"(duq) : "r"(dua), "r"(dub));
		__asm__("dmodu.g  %0, %1, %2" : "=r"(dur) : "r"(dua), "r"(dub));

		if (p != a * b || q != a / b || r != a % b ||
		    up != ua * ub || uq != ua / ub || ur != ua % ub ||
		    dp != da * db || dq != da / db || dr != da % db ||
		    dup != dua * dub || duq != dua / dub || dur != dua % dub) {
			fprintf(stderr, "FAIL: .g integer arithmetic mismatch\n");
			failures++;
		} else {
			printf("PASS (positive): all 12 Loongson-2F .g integer ops\n");
		}
	}

	/* 2. Positive tests: Loongson-2F private 3-operand FMA (.s and .d) */
	{
		float fs = 3.0f, ft = 4.0f;
		float r_madd = 2.0f, r_msub = 2.0f, r_nmadd = 2.0f, r_nmsub = 2.0f;
		double ds = 3.5, dt = 4.0;
		double d_madd = 2.5, d_msub = 2.5, d_nmadd = 2.5, d_nmsub = 2.5;

		__asm__("madd.s  %0, %1, %2" : "+f"(r_madd) : "f"(fs), "f"(ft));
		__asm__("msub.s  %0, %1, %2" : "+f"(r_msub) : "f"(fs), "f"(ft));
		__asm__("nmadd.s %0, %1, %2" : "+f"(r_nmadd) : "f"(fs), "f"(ft));
		__asm__("nmsub.s %0, %1, %2" : "+f"(r_nmsub) : "f"(fs), "f"(ft));

		__asm__("madd.d  %0, %1, %2" : "+f"(d_madd) : "f"(ds), "f"(dt));
		__asm__("msub.d  %0, %1, %2" : "+f"(d_msub) : "f"(ds), "f"(dt));
		__asm__("nmadd.d %0, %1, %2" : "+f"(d_nmadd) : "f"(ds), "f"(dt));
		__asm__("nmsub.d %0, %1, %2" : "+f"(d_nmsub) : "f"(ds), "f"(dt));

		if (r_madd != 14.0f || r_msub != 10.0f ||
		    r_nmadd != -14.0f || r_nmsub != -10.0f ||
		    d_madd != 16.5 || d_msub != 11.5 ||
		    d_nmadd != -16.5 || d_nmsub != -11.5) {
			fprintf(stderr, "FAIL: 3-op FMA mismatch: s=(%.1f,%.1f,%.1f,%.1f) d=(%.1f,%.1f,%.1f,%.1f)\n",
				r_madd, r_msub, r_nmadd, r_nmsub, d_madd, d_msub, d_nmadd, d_nmsub);
			failures++;
		} else {
			printf("PASS (positive): all 8 Loongson-2F 3-operand FMA (.s/.d) ops\n");
		}
	}

	/* 3. Negative tests: MIPS64r2, MIPS-IV 4-op FMA, Loongson-3 LEXT must trap */
	struct sigaction sa = {0};
	sa.sa_handler = on_sigill;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGILL, &sa, NULL);

	failures += expect_sigill("MIPS64r2 seb", illegal_mips64r2_seb);
	failures += expect_sigill("MIPS-IV 4-op madd.d", illegal_mips4_4op_madd_d);
	failures += expect_sigill("Loongson-3 gsldxc1", illegal_loongson3_gsldxc1);

	if (failures) {
		fprintf(stderr, "FAILED (%d failures)\n", failures);
		return 1;
	}
	printf("ALL LOONGSON-2F ISA TESTS PASSED!\n");
	return 0;
}
