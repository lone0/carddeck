/*
 * Real compiler-generated MIPS64r1 workload (zero inline assembly).
 *
 * Cross-compile with -march=mips64 (MIPS64r1):
 *   mips64el-buildroot-linux-gnu-gcc -O2 -march=mips64 -static \
 *       -o test_real_mips64r1 test_real_mips64r1.c
 *
 * GCC -O2 -march=mips64 naturally emits MIPS64r1 mul, madd, clz, dclz, and
 * pref instructions. Without mips64r1_emu.ko on Loongson-2F this traps with
 * SIGILL; with mips64r1_emu.ko loaded it must produce exact results.
 */
#include <stdint.h>
#include <stdio.h>

__attribute__((noinline))
static int32_t dot32(const int32_t *a, const int32_t *b, int n)
{
	int32_t sum = 0;
	for (int i = 0; i < n; i++) {
		__builtin_prefetch(&a[i + 4], 0, 1);
		sum += a[i] * b[i];
	}
	return sum;
}

__attribute__((noinline))
static int64_t sum_clz(const uint32_t *v32, const uint64_t *v64, int n)
{
	int64_t acc = 0;
	for (int i = 0; i < n; i++) {
		if (v32[i])
			acc += __builtin_clz(v32[i]);
		if (v64[i])
			acc += __builtin_clzll(v64[i]);
	}
	return acc;
}

int main(void)
{
	int32_t a[64], b[64];
	uint32_t u32[32];
	uint64_t u64[32];

	for (int i = 0; i < 64; i++) {
		a[i] = (i * 17) - 500;
		b[i] = (i * 13) - 300;
	}
	for (int i = 0; i < 32; i++) {
		u32[i] = 1u << i;
		u64[i] = 1ULL << (i * 2);
	}

	int32_t d = dot32(a, b, 64);
	int64_t c = sum_clz(u32, u64, 32);

	/* Compute expected reference values without relying on compiler ops */
	int64_t exp_d = 0;
	for (int i = 0; i < 64; i++)
		exp_d += (int64_t)a[i] * (int64_t)b[i];
	int64_t exp_c = 0;
	for (int i = 0; i < 32; i++)
		exp_c += (31 - i) + (63 - i * 2);

	if (d != (int32_t)exp_d || c != exp_c) {
		fprintf(stderr, "FAIL: dot32=%d (want %d), sum_clz=%lld (want %lld)\n",
			d, (int32_t)exp_d, (long long)c, (long long)exp_c);
		return 1;
	}
	printf("PASS: real -march=mips64 binary (dot32=%d, sum_clz=%lld)\n",
	       d, (long long)c);
	return 0;
}
