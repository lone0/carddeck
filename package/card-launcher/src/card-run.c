#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define ENV_MAGIC "CDENV1\0\0"
#define ENV_MAGIC_LEN 8
#define ENV_NONCE_LEN 12
#define ENV_TAG_LEN 32
#define ENV_KEY_LEN 32
#define ENV_MAX_SIZE (256 * 1024)

static volatile sig_atomic_t shutting_down = 0;

static void handle_shutdown(int sig)
{
	(void)sig;
	shutting_down = 1;
}

static const char *state_dir(void)
{
	const char *env = getenv("CARDDECK_STATE_DIR");

	return (env && *env) ? env : "/var/lib/carddeck";
}

static bool write_file_atomic_mode(const char *path, const void *data,
		size_t len, mode_t mode)
{
	char tmp[PATH_MAX];
	const unsigned char *bytes = (const unsigned char *)data;
	int fd;
	size_t written = 0;

	if (snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid()) >=
			(int)sizeof(tmp))
		return false;
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, mode);
	if (fd < 0)
		return false;
	(void)fchmod(fd, mode);
	while (written < len) {
		ssize_t n = write(fd, bytes + written, len - written);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			close(fd);
			unlink(tmp);
			return false;
		}
		written += (size_t)n;
	}
	if (fsync(fd) != 0 || close(fd) != 0) {
		unlink(tmp);
		return false;
	}
	if (rename(tmp, path) != 0) {
		unlink(tmp);
		return false;
	}
	return true;
}

static bool write_file_atomic(const char *path, const char *data, size_t len)
{
	return write_file_atomic_mode(path, data, len, 0644);
}

/* ---- Minimal RFC 8439 ChaCha20 + FIPS 180-4 HMAC-SHA256 for env.enc ---- */

static uint32_t load_le32(const uint8_t *p)
{
	return ((uint32_t)p[0]) | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void store_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v & 0xff);
	p[1] = (uint8_t)((v >> 8) & 0xff);
	p[2] = (uint8_t)((v >> 16) & 0xff);
	p[3] = (uint8_t)((v >> 24) & 0xff);
}

static uint32_t rotl32(uint32_t v, unsigned int n)
{
	return (v << n) | (v >> (32 - n));
}

static uint32_t rotr32(uint32_t v, unsigned int n)
{
	return (v >> n) | (v << (32 - n));
}

#define QR(a, b, c, d) do { \
	a += b; d ^= a; d = rotl32(d, 16); \
	c += d; b ^= c; b = rotl32(b, 12); \
	a += b; d ^= a; d = rotl32(d, 8); \
	c += d; b ^= c; b = rotl32(b, 7); \
} while (0)

static void chacha20_block(const uint8_t key[32], const uint8_t nonce[12],
		uint32_t counter, uint8_t out[64])
{
	static const uint32_t sigma[4] = {
		0x61707865u, 0x3320646eu, 0x79622d32u, 0x6b206574u
	};
	uint32_t state[16], work[16];

	for (int i = 0; i < 4; i++)
		state[i] = sigma[i];
	for (int i = 0; i < 8; i++)
		state[4 + i] = load_le32(key + i * 4);
	state[12] = counter;
	for (int i = 0; i < 3; i++)
		state[13 + i] = load_le32(nonce + i * 4);

	memcpy(work, state, sizeof(work));
	for (int i = 0; i < 10; i++) {
		QR(work[0], work[4], work[8],  work[12]);
		QR(work[1], work[5], work[9],  work[13]);
		QR(work[2], work[6], work[10], work[14]);
		QR(work[3], work[7], work[11], work[15]);
		QR(work[0], work[5], work[10], work[15]);
		QR(work[1], work[6], work[11], work[12]);
		QR(work[2], work[7], work[8],  work[13]);
		QR(work[3], work[4], work[9],  work[14]);
	}
	for (int i = 0; i < 16; i++)
		store_le32(out + i * 4, work[i] + state[i]);
}

static void chacha20_xor(const uint8_t key[32], const uint8_t nonce[12],
		uint32_t counter, uint8_t *buf, size_t len)
{
	uint8_t block[64];
	size_t off = 0;

	while (off < len) {
		chacha20_block(key, nonce, counter++, block);
		size_t chunk = len - off;
		if (chunk > 64)
			chunk = 64;
		for (size_t i = 0; i < chunk; i++)
			buf[off + i] ^= block[i];
		off += chunk;
	}
}

struct sha256_ctx {
	uint32_t h[8];
	uint64_t total;
	uint8_t buf[64];
	size_t used;
};

static void sha256_transform(struct sha256_ctx *ctx, const uint8_t block[64])
{
	static const uint32_t k[64] = {
		0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
		0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
		0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
		0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
		0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
		0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
		0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
		0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
		0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
		0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
		0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
		0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
		0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
		0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
		0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
		0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
	};
	uint32_t w[64], a, b, c, d, e, f, g, h;

	for (int i = 0; i < 16; i++) {
		w[i] = ((uint32_t)block[i * 4] << 24) |
		       ((uint32_t)block[i * 4 + 1] << 16) |
		       ((uint32_t)block[i * 4 + 2] << 8) |
		       ((uint32_t)block[i * 4 + 3]);
	}
	for (int i = 16; i < 64; i++) {
		uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	a = ctx->h[0]; b = ctx->h[1]; c = ctx->h[2]; d = ctx->h[3];
	e = ctx->h[4]; f = ctx->h[5]; g = ctx->h[6]; h = ctx->h[7];
	for (int i = 0; i < 64; i++) {
		uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
		uint32_t ch = (e & f) ^ ((~e) & g);
		uint32_t temp1 = h + s1 + ch + k[i] + w[i];
		uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
		uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
		uint32_t temp2 = s0 + maj;
		h = g; g = f; f = e; e = d + temp1;
		d = c; c = b; b = a; a = temp1 + temp2;
	}
	ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
	ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
}

static void sha256_init(struct sha256_ctx *ctx)
{
	ctx->h[0] = 0x6a09e667u; ctx->h[1] = 0xbb67ae85u;
	ctx->h[2] = 0x3c6ef372u; ctx->h[3] = 0xa54ff53au;
	ctx->h[4] = 0x510e527fu; ctx->h[5] = 0x9b05688cu;
	ctx->h[6] = 0x1f83d9abu; ctx->h[7] = 0x5be0cd19u;
	ctx->total = 0;
	ctx->used = 0;
}

static void sha256_update(struct sha256_ctx *ctx, const uint8_t *data, size_t len)
{
	ctx->total += len;
	while (len > 0) {
		size_t take = 64 - ctx->used;
		if (take > len)
			take = len;
		memcpy(ctx->buf + ctx->used, data, take);
		ctx->used += take;
		data += take;
		len -= take;
		if (ctx->used == 64) {
			sha256_transform(ctx, ctx->buf);
			ctx->used = 0;
		}
	}
}

static void sha256_final(struct sha256_ctx *ctx, uint8_t out[32])
{
	uint64_t bits = ctx->total * 8;
	uint8_t pad = 0x80;

	sha256_update(ctx, &pad, 1);
	pad = 0;
	while (ctx->used != 56)
		sha256_update(ctx, &pad, 1);
	uint8_t lenbuf[8];
	for (int i = 0; i < 8; i++)
		lenbuf[i] = (uint8_t)((bits >> (56 - i * 8)) & 0xff);
	sha256_update(ctx, lenbuf, 8);
	for (int i = 0; i < 8; i++) {
		out[i * 4]     = (uint8_t)((ctx->h[i] >> 24) & 0xff);
		out[i * 4 + 1] = (uint8_t)((ctx->h[i] >> 16) & 0xff);
		out[i * 4 + 2] = (uint8_t)((ctx->h[i] >> 8) & 0xff);
		out[i * 4 + 3] = (uint8_t)(ctx->h[i] & 0xff);
	}
}

static void hmac_sha256(const uint8_t key[32], const uint8_t *msg1, size_t len1,
		const uint8_t *msg2, size_t len2, uint8_t out[32])
{
	uint8_t ipad[64], opad[64], inner[32];
	struct sha256_ctx ctx;

	memset(ipad, 0x36, sizeof(ipad));
	memset(opad, 0x5c, sizeof(opad));
	for (int i = 0; i < 32; i++) {
		ipad[i] ^= key[i];
		opad[i] ^= key[i];
	}
	sha256_init(&ctx);
	sha256_update(&ctx, ipad, sizeof(ipad));
	sha256_update(&ctx, msg1, len1);
	sha256_update(&ctx, msg2, len2);
	sha256_final(&ctx, inner);

	sha256_init(&ctx);
	sha256_update(&ctx, opad, sizeof(opad));
	sha256_update(&ctx, inner, sizeof(inner));
	sha256_final(&ctx, out);
}

static bool read_random_bytes(uint8_t *buf, size_t len)
{
	int fd = open("/dev/urandom", O_RDONLY);
	size_t got = 0;

	if (fd < 0)
		return false;
	while (got < len) {
		ssize_t n = read(fd, buf + got, len - got);
		if (n <= 0) {
			if (n < 0 && errno == EINTR)
				continue;
			close(fd);
			return false;
		}
		got += (size_t)n;
	}
	close(fd);
	return true;
}

static bool load_or_create_key(uint8_t key[ENV_KEY_LEN], bool create)
{
	char path[PATH_MAX];
	int fd;

	if (snprintf(path, sizeof(path), "%s/.key", state_dir()) >= (int)sizeof(path))
		return false;
	fd = open(path, O_RDONLY);
	if (fd >= 0) {
		ssize_t n = read(fd, key, ENV_KEY_LEN);
		close(fd);
		return n == ENV_KEY_LEN;
	}
	if (!create || errno != ENOENT)
		return false;
	if (!read_random_bytes(key, ENV_KEY_LEN))
		return false;
	return write_file_atomic_mode(path, key, ENV_KEY_LEN, 0600);
}

static int run_save_env(const char *card_id)
{
	char env_path[PATH_MAX];
	uint8_t key[ENV_KEY_LEN];
	uint8_t nonce[ENV_NONCE_LEN];
	uint8_t mac_block[64];
	uint8_t header[ENV_MAGIC_LEN + ENV_NONCE_LEN];
	uint8_t *plain = NULL;
	size_t cap = 4096, len = 0;

	if (!card_id || !*card_id)
		return 2;
	if (snprintf(env_path, sizeof(env_path), "%s/cards/%s/env.enc",
			state_dir(), card_id) >= (int)sizeof(env_path))
		return 1;

	plain = malloc(cap);
	if (!plain)
		return 1;
	while (true) {
		if (len == cap) {
			if (cap >= ENV_MAX_SIZE) {
				free(plain);
				return 1;
			}
			cap *= 2;
			if (cap > ENV_MAX_SIZE)
				cap = ENV_MAX_SIZE;
			uint8_t *grown = realloc(plain, cap);
			if (!grown) {
				free(plain);
				return 1;
			}
			plain = grown;
		}
		ssize_t n = read(STDIN_FILENO, plain + len, cap - len);
		if (n == 0)
			break;
		if (n < 0) {
			if (errno == EINTR)
				continue;
			free(plain);
			return 1;
		}
		len += (size_t)n;
	}

	if (len == 0) {
		free(plain);
		unlink(env_path);
		return 0;
	}

	if (!load_or_create_key(key, true) || !read_random_bytes(nonce, sizeof(nonce))) {
		free(plain);
		return 1;
	}

	chacha20_block(key, nonce, 0, mac_block);
	chacha20_xor(key, nonce, 1, plain, len);

	memcpy(header, ENV_MAGIC, ENV_MAGIC_LEN);
	memcpy(header + ENV_MAGIC_LEN, nonce, ENV_NONCE_LEN);

	uint8_t tag[ENV_TAG_LEN];
	hmac_sha256(mac_block, header, sizeof(header), plain, len, tag);

	size_t out_len = sizeof(header) + ENV_TAG_LEN + len;
	uint8_t *out = malloc(out_len);
	if (!out) {
		free(plain);
		return 1;
	}
	memcpy(out, header, sizeof(header));
	memcpy(out + sizeof(header), tag, ENV_TAG_LEN);
	memcpy(out + sizeof(header) + ENV_TAG_LEN, plain, len);
	free(plain);

	bool ok = write_file_atomic_mode(env_path, out, out_len, 0600);
	free(out);
	return ok ? 0 : 1;
}

static int run_load_env(const char *card_id)
{
	char env_path[PATH_MAX];
	uint8_t key[ENV_KEY_LEN];
	uint8_t mac_block[64];
	uint8_t expected[ENV_TAG_LEN];
	struct stat st;
	int fd;

	if (!card_id || !*card_id)
		return 2;
	if (snprintf(env_path, sizeof(env_path), "%s/cards/%s/env.enc",
			state_dir(), card_id) >= (int)sizeof(env_path))
		return 1;

	fd = open(env_path, O_RDONLY);
	if (fd < 0)
		return errno == ENOENT ? 0 : 1;
	if (fstat(fd, &st) != 0 || st.st_size < (off_t)(ENV_MAGIC_LEN + ENV_NONCE_LEN + ENV_TAG_LEN) ||
			st.st_size > (off_t)(ENV_MAGIC_LEN + ENV_NONCE_LEN + ENV_TAG_LEN + ENV_MAX_SIZE)) {
		close(fd);
		return 1;
	}
	size_t total = (size_t)st.st_size;
	uint8_t *buf = malloc(total);
	if (!buf) {
		close(fd);
		return 1;
	}
	size_t got = 0;
	while (got < total) {
		ssize_t n = read(fd, buf + got, total - got);
		if (n <= 0) {
			if (n < 0 && errno == EINTR)
				continue;
			free(buf);
			close(fd);
			return 1;
		}
		got += (size_t)n;
	}
	close(fd);

	if (memcmp(buf, ENV_MAGIC, ENV_MAGIC_LEN) != 0 || !load_or_create_key(key, false)) {
		free(buf);
		return 1;
	}
	const uint8_t *nonce = buf + ENV_MAGIC_LEN;
	const uint8_t *tag = buf + ENV_MAGIC_LEN + ENV_NONCE_LEN;
	uint8_t *cipher = buf + ENV_MAGIC_LEN + ENV_NONCE_LEN + ENV_TAG_LEN;
	size_t clen = total - (ENV_MAGIC_LEN + ENV_NONCE_LEN + ENV_TAG_LEN);

	chacha20_block(key, nonce, 0, mac_block);
	hmac_sha256(mac_block, buf, ENV_MAGIC_LEN + ENV_NONCE_LEN, cipher, clen, expected);

	uint8_t diff = 0;
	for (int i = 0; i < ENV_TAG_LEN; i++)
		diff |= expected[i] ^ tag[i];
	if (diff != 0) {
		free(buf);
		return 1;
	}

	chacha20_xor(key, nonce, 1, cipher, clen);
	size_t written = 0;
	while (written < clen) {
		ssize_t n = write(STDOUT_FILENO, cipher + written, clen - written);
		if (n <= 0) {
			if (n < 0 && errno == EINTR)
				continue;
			free(buf);
			return 1;
		}
		written += (size_t)n;
	}
	free(buf);
	return 0;
}

static bool read_single_line(const char *path, char *buf, size_t size)
{
	FILE *file = fopen(path, "r");
	size_t len;

	if (!file)
		return false;
	if (!fgets(buf, (int)size, file)) {
		fclose(file);
		return false;
	}
	fclose(file);
	len = strlen(buf);
	while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
		buf[--len] = '\0';
	return len > 0;
}

static bool load_argv(const char *path, char **raw_out, char ***argv_out)
{
	FILE *file = fopen(path, "rb");
	long fsize;
	char *raw;
	size_t nread, count = 0;
	char **argv;

	if (!file)
		return false;
	if (fseek(file, 0, SEEK_END) != 0 || (fsize = ftell(file)) <= 0 ||
			fsize > 65536 || fseek(file, 0, SEEK_SET) != 0) {
		fclose(file);
		return false;
	}
	raw = malloc((size_t)fsize + 1);
	if (!raw) {
		fclose(file);
		return false;
	}
	nread = fread(raw, 1, (size_t)fsize, file);
	fclose(file);
	if (nread == 0) {
		free(raw);
		return false;
	}
	raw[nread] = '\0';

	for (size_t i = 0; i < nread; ) {
		if (raw[i] == '\0') {
			i++;
			continue;
		}
		count++;
		i += strlen(raw + i) + 1;
	}
	if (count == 0) {
		free(raw);
		return false;
	}
	argv = calloc(count + 1, sizeof(*argv));
	if (!argv) {
		free(raw);
		return false;
	}
	size_t idx = 0;
	for (size_t i = 0; i < nread && idx < count; ) {
		if (raw[i] == '\0') {
			i++;
			continue;
		}
		argv[idx++] = raw + i;
		i += strlen(raw + i) + 1;
	}
	argv[idx] = NULL;
	*raw_out = raw;
	*argv_out = argv;
	return true;
}

static void sync_child_cwd(pid_t child, const char *cwd_path,
		char *last_cwd, size_t last_size)
{
	char proc_path[64];
	char current[PATH_MAX];
	ssize_t n;

	if (child <= 0)
		return;
	snprintf(proc_path, sizeof(proc_path), "/proc/%ld/cwd", (long)child);
	n = readlink(proc_path, current, sizeof(current) - 2);
	if (n <= 0 || (size_t)n >= sizeof(current) - 2)
		return;
	current[n] = '\0';
	if (strcmp(current, last_cwd) == 0)
		return;
	snprintf(last_cwd, last_size, "%s", current);
	current[n] = '\n';
	current[n + 1] = '\0';
	write_file_atomic(cwd_path, current, (size_t)n + 1);
}

static bool wait_for_restart_or_close(void)
{
	while (!shutting_down) {
		struct pollfd fd = {STDIN_FILENO, POLLIN, 0};
		int res = poll(&fd, 1, 250);

		if (res < 0) {
			if (errno == EINTR)
				continue;
			return false;
		}
		if (res == 0)
			continue;
		if (fd.revents & POLLIN) {
			char buf[64];
			ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));

			if (n <= 0)
				return false;
			for (ssize_t i = 0; i < n; i++) {
				if (buf[i] == '\n' || buf[i] == '\r')
					return true;
			}
		}
		if (fd.revents & (POLLHUP | POLLERR | POLLNVAL))
			return false;
	}
	return false;
}

static void hold_dead_card(const char *message)
{
	fprintf(stderr, "\r\n\033[1;31m[CardDeck: %s]\033[0m\r\n"
		"\033[33mPress Alt+Q to close this card.\033[0m\r\n", message);
	fflush(stderr);
	while (!shutting_down) {
		struct pollfd fd = {STDIN_FILENO, POLLIN, 0};
		int res = poll(&fd, 1, 500);
		if (res > 0 && (fd.revents & (POLLHUP | POLLERR | POLLNVAL)))
			break;
		if (res > 0 && (fd.revents & POLLIN)) {
			char buf[64];
			if (read(STDIN_FILENO, buf, sizeof(buf)) <= 0)
				break;
		}
	}
}

int main(int argc, char **argv)
{
	char card_dir[PATH_MAX];
	char argv_path[PATH_MAX];
	char cwd_path[PATH_MAX];
	char saved_cwd[PATH_MAX] = "";
	char *raw_argv = NULL;
	char **cmd_argv = NULL;
	struct sigaction sa = {0};

	if (argc == 3 && strcmp(argv[1], "--save-env") == 0)
		return run_save_env(argv[2]);
	if (argc == 3 && strcmp(argv[1], "--load-env") == 0)
		return run_load_env(argv[2]);

	if (argc != 2 || !argv[1][0]) {
		fprintf(stderr, "Usage: card-run <card-id>\n");
		return 2;
	}

	sa.sa_handler = handle_shutdown;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);

	signal(SIGINT, SIG_IGN);
	signal(SIGQUIT, SIG_IGN);

	if (snprintf(card_dir, sizeof(card_dir), "%s/cards/%s",
			state_dir(), argv[1]) >= (int)sizeof(card_dir) ||
	    snprintf(argv_path, sizeof(argv_path), "%s/argv",
			card_dir) >= (int)sizeof(argv_path) ||
	    snprintf(cwd_path, sizeof(cwd_path), "%s/cwd",
			card_dir) >= (int)sizeof(cwd_path)) {
		hold_dead_card("card state path too long");
		return 1;
	}

	if (!load_argv(argv_path, &raw_argv, &cmd_argv)) {
		hold_dead_card("failed to load card command specification");
		return 1;
	}

	setenv("CARDDECK_CARD_ID", argv[1], 1);
	setenv("CARDDECK_CARD_DIR", card_dir, 1);

	while (!shutting_down) {
		pid_t child;
		int status = 0;
		unsigned int ticks = 0;

		if (read_single_line(cwd_path, saved_cwd, sizeof(saved_cwd))) {
			if (chdir(saved_cwd) != 0) {
				const char *fallback = getenv("HOME");
				if (!fallback || !*fallback || chdir(fallback) != 0) {
					fallback = "/";
					if (chdir(fallback) != 0)
						fallback = ".";
				}
				fprintf(stderr, "\033[33m[CardDeck: directory '%s' unavailable; using '%s']\033[0m\r\n",
					saved_cwd, fallback);
				fflush(stderr);
				snprintf(saved_cwd, sizeof(saved_cwd), "%s", fallback);
			}
		} else {
			const char *home = getenv("HOME");
			if (home && *home && chdir(home) == 0)
				snprintf(saved_cwd, sizeof(saved_cwd), "%s", home);
		}

		child = fork();
		if (child < 0) {
			fprintf(stderr, "card-run: fork failed: %s\n", strerror(errno));
			if (!wait_for_restart_or_close())
				break;
			continue;
		}
		if (child == 0) {
			signal(SIGINT, SIG_DFL);
			signal(SIGQUIT, SIG_DFL);
			signal(SIGTERM, SIG_DFL);
			signal(SIGHUP, SIG_DFL);
			execvp(cmd_argv[0], cmd_argv);
			fprintf(stderr, "card-run: failed to execute '%s': %s\n",
				cmd_argv[0], strerror(errno));
			fflush(stderr);
			_exit(127);
		}

		while (true) {
			pid_t done = waitpid(child, &status, WNOHANG);

			if (done == child)
				break;
			if (done < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			if (shutting_down) {
				sync_child_cwd(child, cwd_path, saved_cwd, sizeof(saved_cwd));
				kill(child, SIGTERM);
				for (int i = 0; i < 10; i++) {
					if (waitpid(child, &status, WNOHANG) == child)
						break;
					struct timespec ts = {0, 50000000L};
					nanosleep(&ts, NULL);
				}
				break;
			}
			if (++ticks >= 20) {
				ticks = 0;
				sync_child_cwd(child, cwd_path, saved_cwd, sizeof(saved_cwd));
			}
			struct timespec ts = {0, 100000000L};
			nanosleep(&ts, NULL);
		}

		if (shutting_down)
			break;

		if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
			break;

		if (WIFEXITED(status)) {
			fprintf(stderr, "\r\n\033[1;31m[CardDeck: '%s' exited with status %d]\033[0m\r\n",
				cmd_argv[0], WEXITSTATUS(status));
		} else if (WIFSIGNALED(status)) {
			int sig = WTERMSIG(status);
			if (sig == SIGTERM || sig == SIGHUP)
				break;
			fprintf(stderr, "\r\n\033[1;31m[CardDeck: '%s' terminated by signal %d]\033[0m\r\n",
				cmd_argv[0], sig);
		}
		fprintf(stderr, "\033[33mPress Enter to restart, or Alt+Q to close this card.\033[0m\r\n");
		fflush(stderr);

		if (!wait_for_restart_or_close())
			break;
	}

	free(cmd_argv);
	free(raw_argv);
	return 0;
}
