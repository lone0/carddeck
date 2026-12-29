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
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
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
static int event_pipe[2] = {-1, -1};

static void emit_event_byte(char byte)
{
	int saved = errno;

	if (event_pipe[1] >= 0) {
		ssize_t ignored = write(event_pipe[1], &byte, 1);
		(void)ignored;
	}
	errno = saved;
}

static void handle_shutdown(int sig)
{
	(void)sig;
	shutting_down = 1;
	emit_event_byte('S');
}

static void handle_sigchld(int sig)
{
	(void)sig;
	emit_event_byte('C');
}

static void handle_sigusr1(int sig)
{
	(void)sig;
	emit_event_byte('P');
}

static void handle_sigusr2(int sig)
{
	(void)sig;
	emit_event_byte('R');
}

static void notify_launcher(void)
{
	const char *sock_env = getenv("CARDDECK_SOCKET");
	char sock_path[PATH_MAX];
	struct sockaddr_un addr;
	int fd;

	if (shutting_down)
		return;
	if (sock_env && *sock_env) {
		snprintf(sock_path, sizeof(sock_path), "%s", sock_env);
	} else {
		const char *rt = getenv("XDG_RUNTIME_DIR");
		if (!rt || !*rt)
			rt = "/tmp";
		snprintf(sock_path, sizeof(sock_path), "%s/card-launcher.sock", rt);
	}
	size_t slen = strlen(sock_path);
	if (slen == 0 || slen >= sizeof(addr.sun_path))
		return;

	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return;
	int fl = fcntl(fd, F_GETFL, 0);
	if (fl >= 0)
		fcntl(fd, F_SETFL, fl | O_NONBLOCK);
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	memcpy(addr.sun_path, sock_path, slen + 1);
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
		ssize_t ignored = send(fd, "NOTIFY\0", 7, MSG_NOSIGNAL);
		(void)ignored;
	}
	close(fd);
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

static bool encrypt_buffer_to_file(const char *out_path,
		const uint8_t *plain, size_t len)
{
	uint8_t key[ENV_KEY_LEN];
	uint8_t nonce[ENV_NONCE_LEN];
	uint8_t mac_block[64];
	uint8_t header[ENV_MAGIC_LEN + ENV_NONCE_LEN];
	uint8_t tag[ENV_TAG_LEN];

	if (len == 0) {
		unlink(out_path);
		return true;
	}
	if (!load_or_create_key(key, true) || !read_random_bytes(nonce, sizeof(nonce)))
		return false;

	uint8_t *cipher = malloc(len);
	if (!cipher)
		return false;
	memcpy(cipher, plain, len);

	chacha20_block(key, nonce, 0, mac_block);
	chacha20_xor(key, nonce, 1, cipher, len);

	memcpy(header, ENV_MAGIC, ENV_MAGIC_LEN);
	memcpy(header + ENV_MAGIC_LEN, nonce, ENV_NONCE_LEN);
	hmac_sha256(mac_block, header, sizeof(header), cipher, len, tag);

	size_t out_len = sizeof(header) + ENV_TAG_LEN + len;
	uint8_t *out = malloc(out_len);
	if (!out) {
		free(cipher);
		return false;
	}
	memcpy(out, header, sizeof(header));
	memcpy(out + sizeof(header), tag, ENV_TAG_LEN);
	memcpy(out + sizeof(header) + ENV_TAG_LEN, cipher, len);
	free(cipher);

	bool ok = write_file_atomic_mode(out_path, out, out_len, 0600);
	free(out);
	return ok;
}

static int run_save_env(const char *card_id)
{
	char env_path[PATH_MAX];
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

	bool ok = encrypt_buffer_to_file(env_path, plain, len);
	free(plain);
	return ok ? 0 : 1;
}

static bool decrypt_file_alloc(const char *enc_path,
		uint8_t **plain_out, size_t *len_out)
{
	uint8_t key[ENV_KEY_LEN];
	uint8_t mac_block[64];
	uint8_t expected[ENV_TAG_LEN];
	struct stat st;
	int fd;

	*plain_out = NULL;
	*len_out = 0;

	fd = open(enc_path, O_RDONLY);
	if (fd < 0)
		return false;
	if (fstat(fd, &st) != 0 || st.st_size < (off_t)(ENV_MAGIC_LEN + ENV_NONCE_LEN + ENV_TAG_LEN) ||
			st.st_size > (off_t)(ENV_MAGIC_LEN + ENV_NONCE_LEN + ENV_TAG_LEN + ENV_MAX_SIZE)) {
		close(fd);
		return false;
	}
	size_t total = (size_t)st.st_size;
	uint8_t *buf = malloc(total + 1);
	if (!buf) {
		close(fd);
		return false;
	}
	size_t got = 0;
	while (got < total) {
		ssize_t n = read(fd, buf + got, total - got);
		if (n <= 0) {
			if (n < 0 && errno == EINTR)
				continue;
			free(buf);
			close(fd);
			return false;
		}
		got += (size_t)n;
	}
	close(fd);

	if (memcmp(buf, ENV_MAGIC, ENV_MAGIC_LEN) != 0 || !load_or_create_key(key, false)) {
		free(buf);
		return false;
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
		return false;
	}

	chacha20_xor(key, nonce, 1, cipher, clen);
	uint8_t *plain = malloc(clen + 1);
	if (!plain) {
		free(buf);
		return false;
	}
	memcpy(plain, cipher, clen);
	plain[clen] = '\0';
	free(buf);
	*plain_out = plain;
	*len_out = clen;
	return true;
}

static int decrypt_file_to_stdout(const char *enc_path)
{
	uint8_t *plain = NULL;
	size_t clen = 0;

	if (access(enc_path, F_OK) != 0 && errno == ENOENT)
		return 0;
	if (!decrypt_file_alloc(enc_path, &plain, &clen))
		return 1;
	size_t written = 0;
	while (written < clen) {
		ssize_t n = write(STDOUT_FILENO, plain + written, clen - written);
		if (n <= 0) {
			if (n < 0 && errno == EINTR)
				continue;
			free(plain);
			return 1;
		}
		written += (size_t)n;
	}
	free(plain);
	return 0;
}

static int run_load_env_file(const char *card_id, const char *filename)
{
	char path[PATH_MAX];

	if (!card_id || !*card_id)
		return 2;
	if (snprintf(path, sizeof(path), "%s/cards/%s/%s",
			state_dir(), card_id, filename) >= (int)sizeof(path))
		return 1;
	return decrypt_file_to_stdout(path);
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

static void runtime_fg_path(const char *card_id, char *buf, size_t size)
{
	const char *rt = getenv("XDG_RUNTIME_DIR");

	if (!rt || !*rt)
		rt = "/tmp";
	snprintf(buf, size, "%s/carddeck-fg-%s", rt, card_id);
}

static bool format_proc_label(pid_t pid, char *out, size_t size)
{
	char proc_path[64];
	char raw[512];
	int fd;
	ssize_t n;

	if (pid <= 0 || size < 4)
		return false;
	snprintf(proc_path, sizeof(proc_path), "/proc/%ld/cmdline", (long)pid);
	fd = open(proc_path, O_RDONLY);
	if (fd >= 0) {
		n = read(fd, raw, sizeof(raw) - 1);
		close(fd);
		if (n > 0) {
			raw[n] = '\0';
			const char *arg0 = raw;
			if (*arg0 == '-')
				arg0++;
			const char *slash = strrchr(arg0, '/');
			const char *name = slash ? slash + 1 : arg0;
			const char *arg1 = NULL;
			size_t len0 = strlen(raw);

			if (len0 + 1 < (size_t)n && raw[len0 + 1] != '\0')
				arg1 = raw + len0 + 1;

			bool is_shell = (strcmp(name, "bash") == 0 ||
					strcmp(name, "sh") == 0 ||
					strcmp(name, "ash") == 0 ||
					strcmp(name, "dash") == 0 ||
					strcmp(name, "zsh") == 0);
			bool is_interp = (strncmp(name, "python", 6) == 0 ||
					strcmp(name, "node") == 0 ||
					strcmp(name, "ruby") == 0 ||
					strcmp(name, "perl") == 0);
			if (arg1 && !(is_shell && arg1[0] == '-')) {
				const char *disp1 = arg1;
				if (is_interp) {
					const char *s1 = strrchr(arg1, '/');
					if (s1 && s1[1])
						disp1 = s1 + 1;
				}
				snprintf(out, size, "%s %s", name, disp1);
			} else
				snprintf(out, size, "%s", name);

			for (char *p = out; *p; p++) {
				if ((unsigned char)*p < 0x20 || (unsigned char)*p == 0x7f)
					*p = ' ';
			}
			return out[0] != '\0';
		}
	}

	snprintf(proc_path, sizeof(proc_path), "/proc/%ld/comm", (long)pid);
	return read_single_line(proc_path, out, size);
}

static bool format_argv_label(char **cmd_argv, char *out, size_t size)
{
	if (!cmd_argv || !cmd_argv[0] || size < 4)
		return false;
	const char *arg0 = cmd_argv[0];
	if (*arg0 == '-')
		arg0++;
	const char *slash = strrchr(arg0, '/');
	const char *name = slash ? slash + 1 : arg0;
	const char *arg1 = cmd_argv[1];
	bool is_shell = (strcmp(name, "bash") == 0 ||
			strcmp(name, "sh") == 0 ||
			strcmp(name, "ash") == 0 ||
			strcmp(name, "dash") == 0 ||
			strcmp(name, "zsh") == 0);
	if (arg1 && *arg1 && !(is_shell && arg1[0] == '-'))
		snprintf(out, size, "%s %s", name, arg1);
	else
		snprintf(out, size, "%s", name);
	for (char *p = out; *p; p++) {
		if ((unsigned char)*p < 0x20 || (unsigned char)*p == 0x7f)
			*p = ' ';
	}
	return out[0] != '\0';
}

static void write_fg_label(const char *fg_path, const char *label,
		char *last_fg, size_t last_size)
{
	char line[96];

	if (!label || !*label || strcmp(label, last_fg) == 0)
		return;
	snprintf(last_fg, last_size, "%s", label);
	int n = snprintf(line, sizeof(line), "%s\n", label);
	if (n > 0 && (size_t)n < sizeof(line) &&
			write_file_atomic(fg_path, line, (size_t)n))
		notify_launcher();
}

static void sync_child_fg(pid_t child, const char *fg_path,
		char *last_fg, size_t last_size)
{
	char current[64] = "";
	pid_t fg = tcgetpgrp(STDIN_FILENO);

	if (fg <= 0 || fg == getpgrp())
		fg = child;
	if (!format_proc_label(fg, current, sizeof(current)) && fg != child)
		format_proc_label(child, current, sizeof(current));
	if (current[0])
		write_fg_label(fg_path, current, last_fg, last_size);
}

enum resume_mode {
	RESUME_NONE = 0,
	RESUME_HINT,
	RESUME_AUTO,
};

struct fg_resume_state {
	pid_t tracked_fg;
	struct timespec since;
	enum resume_mode saved_mode;
	bool is_tui;
	bool shortcut_recorded;
	unsigned int clear_ticks;
	char argv_path[PATH_MAX];
	char mode_path[PATH_MAX];
	char env_path[PATH_MAX];
};

static long long elapsed_ms_since(const struct timespec *since,
		const struct timespec *now)
{
	return (long long)(now->tv_sec - since->tv_sec) * 1000LL +
		(long long)(now->tv_nsec - since->tv_nsec) / 1000000LL;
}

static bool is_interactive_shell_argv(char **cmd_argv)
{
	if (!cmd_argv || !cmd_argv[0])
		return false;
	const char *arg0 = cmd_argv[0];
	if (*arg0 == '-')
		arg0++;
	const char *slash = strrchr(arg0, '/');
	const char *name = slash ? slash + 1 : arg0;
	if (strcmp(name, "bash") != 0 && strcmp(name, "sh") != 0 &&
	    strcmp(name, "ash") != 0 && strcmp(name, "dash") != 0 &&
	    strcmp(name, "zsh") != 0)
		return false;
	for (size_t i = 1; cmd_argv[i]; i++) {
		if (strcmp(cmd_argv[i], "-c") == 0)
			return false;
	}
	return true;
}

static long get_resume_dwell_sec(void)
{
	const char *env = getenv("CARDDECK_RESUME_DWELL_SEC");

	if (env && *env) {
		char *end = NULL;
		long val = strtol(env, &end, 10);
		if (end != env && val >= 0 && val <= 3600)
			return val;
	}
	return 15;
}

static bool is_power_command(const char *arg0)
{
	static const char *const blocked[] = {
		"reboot", "poweroff", "halt", "shutdown",
		"init", "telinit", "systemctl",
	};

	if (!arg0 || !*arg0)
		return true;
	if (*arg0 == '-')
		arg0++;
	const char *slash = strrchr(arg0, '/');
	const char *name = slash ? slash + 1 : arg0;
	for (size_t i = 0; i < sizeof(blocked) / sizeof(blocked[0]); i++) {
		if (strcmp(name, blocked[i]) == 0)
			return true;
	}
	return false;
}

static bool is_volatile_env_key(const char *entry, size_t klen)
{
	static const char *const exact[] = {
		"PWD", "OLDPWD", "SHLVL", "PPID", "_",
		"DISPLAY", "WAYLAND_DISPLAY", "DBUS_SESSION_BUS_ADDRESS",
		"XDG_RUNTIME_DIR", "XAUTHORITY", "WINDOWID",
		"TMUX", "TMUX_PANE", "TMUX_PLUGIN_MANAGER_PATH",
		"PS1", "PROMPT_COMMAND",
	};
	for (size_t i = 0; i < sizeof(exact) / sizeof(exact[0]); i++) {
		if (strlen(exact[i]) == klen && memcmp(entry, exact[i], klen) == 0)
			return true;
	}
	if ((klen >= 9 && memcmp(entry, "CARDDECK_", 9) == 0) ||
	    (klen >= 4 && memcmp(entry, "SSH_", 4) == 0) ||
	    (klen >= 10 && memcmp(entry, "_CARDDECK_", 10) == 0))
		return true;
	return false;
}

static uint8_t *read_proc_blob(pid_t pid, const char *leaf, size_t max_bytes, size_t *out_len)
{
	char path[64];
	int fd;
	uint8_t *buf;
	size_t cap = 4096, len = 0;

	snprintf(path, sizeof(path), "/proc/%ld/%s", (long)pid, leaf);
	fd = open(path, O_RDONLY);
	if (fd < 0)
		return NULL;
	buf = malloc(cap);
	if (!buf) {
		close(fd);
		return NULL;
	}
	while (len < max_bytes) {
		if (len == cap) {
			cap *= 2;
			if (cap > max_bytes)
				cap = max_bytes;
			uint8_t *grown = realloc(buf, cap);
			if (!grown) {
				free(buf);
				close(fd);
				return NULL;
			}
			buf = grown;
		}
		ssize_t n = read(fd, buf + len, cap - len);
		if (n <= 0) {
			if (n < 0 && errno == EINTR)
				continue;
			break;
		}
		len += (size_t)n;
	}
	close(fd);
	if (len == 0) {
		free(buf);
		return NULL;
	}
	*out_len = len;
	return buf;
}

static void save_resume_env(pid_t fg, const char *env_enc_path)
{
	size_t raw_len = 0;
	uint8_t *raw = read_proc_blob(fg, "environ", ENV_MAX_SIZE, &raw_len);
	uint8_t *filtered;
	size_t out_len = 0;

	if (!raw) {
		unlink(env_enc_path);
		return;
	}
	filtered = malloc(raw_len + 1);
	if (!filtered) {
		free(raw);
		return;
	}
	size_t i = 0;
	while (i < raw_len) {
		size_t start = i;
		while (i < raw_len && raw[i] != '\0')
			i++;
		size_t elen = i - start;
		if (i < raw_len && raw[i] == '\0')
			i++;
		if (elen == 0)
			continue;
		const char *entry = (const char *)(raw + start);
		const char *eq = memchr(entry, '=', elen);
		if (!eq || eq == entry)
			continue;
		if (is_volatile_env_key(entry, (size_t)(eq - entry)))
			continue;
		memcpy(filtered + out_len, entry, elen);
		filtered[out_len + elen] = '\0';
		out_len += elen + 1;
	}
	free(raw);
	encrypt_buffer_to_file(env_enc_path, filtered, out_len);
	free(filtered);
}

static bool is_shell_name(const char *arg0)
{
	if (!arg0 || !*arg0)
		return false;
	if (*arg0 == '-')
		arg0++;
	const char *slash = strrchr(arg0, '/');
	const char *name = slash ? slash + 1 : arg0;
	return strcmp(name, "bash") == 0 || strcmp(name, "sh") == 0 ||
		strcmp(name, "ash") == 0 || strcmp(name, "dash") == 0 ||
		strcmp(name, "zsh") == 0;
}

static long get_shortcut_min_runs(void)
{
	const char *env = getenv("CARDDECK_SHORTCUT_MIN_RUNS");

	if (env && *env) {
		char *end = NULL;
		long val = strtol(env, &end, 10);
		if (end != env && val >= 1 && val <= 1000)
			return val;
	}
	return 2;
}

static bool mkdir_p_mode(const char *path, mode_t mode)
{
	char tmp[PATH_MAX];
	size_t len = strlen(path);

	if (len == 0 || len >= sizeof(tmp))
		return false;
	memcpy(tmp, path, len + 1);
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(tmp, mode) != 0 && errno != EEXIST)
				return false;
			*p = '/';
		}
	}
	return mkdir(tmp, mode) == 0 || errno == EEXIST;
}

static uint64_t fnv1a_64_update(uint64_t h, const uint8_t *data, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		h ^= (uint64_t)data[i];
		h *= 1099511628211ULL;
	}
	return h;
}

static void record_learned_shortcut(pid_t child, pid_t fg,
		const uint8_t *cmd, size_t cmd_len)
{
	char cwd[PATH_MAX] = "";
	char proc_path[64];
	char title[64] = "";
	char sc_dir[PATH_MAX];
	char path[PATH_MAX];
	ssize_t n;

	if (!cmd || cmd_len == 0 || is_shell_name((const char *)cmd))
		return;

	snprintf(proc_path, sizeof(proc_path), "/proc/%ld/cwd", (long)fg);
	n = readlink(proc_path, cwd, sizeof(cwd) - 1);
	if (n <= 0) {
		snprintf(proc_path, sizeof(proc_path), "/proc/%ld/cwd", (long)child);
		n = readlink(proc_path, cwd, sizeof(cwd) - 1);
	}
	if (n > 0 && (size_t)n < sizeof(cwd))
		cwd[n] = '\0';
	else {
		const char *home = getenv("HOME");
		snprintf(cwd, sizeof(cwd), "%s", (home && *home) ? home : "/");
	}

	if (!format_proc_label(fg, title, sizeof(title)))
		return;

	/* Deterministic 64-bit FNV-1a ID over (argv, cwd) */
	uint64_t hash = 14695981039346656037ULL;
	uint8_t sep = 0xff;
	hash = fnv1a_64_update(hash, cmd, cmd_len);
	hash = fnv1a_64_update(hash, &sep, 1);
	hash = fnv1a_64_update(hash, (const uint8_t *)cwd, strlen(cwd));

	if (snprintf(sc_dir, sizeof(sc_dir), "%s/shortcuts/%016llx",
			state_dir(), (unsigned long long)hash) >= (int)sizeof(sc_dir))
		return;
	if (!mkdir_p_mode(sc_dir, 0700))
		return;

	long long now_sec = (long long)time(NULL);
	long long count = 0;
	long long first_used = now_sec;
	if (snprintf(path, sizeof(path), "%s/meta", sc_dir) < (int)sizeof(path)) {
		FILE *mf = fopen(path, "r");
		if (mf) {
			char line[128];
			while (fgets(line, sizeof(line), mf)) {
				long long val = 0;
				if (sscanf(line, "count=%lld", &val) == 1 && val > 0)
					count = val;
				else if (sscanf(line, "first_used=%lld", &val) == 1 && val > 0)
					first_used = val;
			}
			fclose(mf);
		}
	}
	count++;

	char line[PATH_MAX];
	if (snprintf(path, sizeof(path), "%s/title", sc_dir) < (int)sizeof(path)) {
		int len = snprintf(line, sizeof(line), "%s\n", title);
		if (len > 0 && (size_t)len < sizeof(line))
			write_file_atomic(path, line, (size_t)len);
	}
	if (snprintf(path, sizeof(path), "%s/argv", sc_dir) < (int)sizeof(path))
		write_file_atomic_mode(path, cmd, cmd_len, 0600);
	if (snprintf(path, sizeof(path), "%s/cwd", sc_dir) < (int)sizeof(path)) {
		int len = snprintf(line, sizeof(line), "%s\n", cwd);
		if (len > 0 && (size_t)len < sizeof(line))
			write_file_atomic(path, line, (size_t)len);
	}
	if (snprintf(path, sizeof(path), "%s/env.enc", sc_dir) < (int)sizeof(path))
		save_resume_env(fg, path);
	if (snprintf(path, sizeof(path), "%s/meta", sc_dir) < (int)sizeof(path)) {
		int len = snprintf(line, sizeof(line),
			"count=%lld\nfirst_used=%lld\nlast_used=%lld\n",
			count, first_used, now_sec);
		if (len > 0 && (size_t)len < sizeof(line))
			write_file_atomic(path, line, (size_t)len);
	}

	if (count >= get_shortcut_min_runs())
		notify_launcher();
}

static void apply_launch_env(const char *enc_path)
{
	uint8_t *plain = NULL;
	size_t len = 0;

	if (!decrypt_file_alloc(enc_path, &plain, &len))
		return;

	size_t i = 0;
	while (i < len) {
		size_t start = i;
		while (i < len && plain[i] != '\0')
			i++;
		size_t elen = i - start;
		if (i < len && plain[i] == '\0')
			i++;
		if (elen == 0)
			continue;
		char *entry = (char *)(plain + start);
		char *eq = memchr(entry, '=', elen);
		if (!eq || eq == entry)
			continue;
		size_t klen = (size_t)(eq - entry);
		if (is_volatile_env_key(entry, klen))
			continue;
		*eq = '\0';
		setenv(entry, eq + 1, 1);
	}
	free(plain);
}

static void clear_resume_state(struct fg_resume_state *res)
{
	if (res->saved_mode != RESUME_NONE) {
		unlink(res->argv_path);
		unlink(res->mode_path);
		unlink(res->env_path);
		res->saved_mode = RESUME_NONE;
	}
	res->tracked_fg = 0;
	res->is_tui = false;
	res->shortcut_recorded = false;
	res->clear_ticks = 0;
}

static bool tty_is_hungup(void)
{
	struct pollfd pfd = {STDIN_FILENO, 0, 0};

	return poll(&pfd, 1, 0) > 0 &&
		(pfd.revents & (POLLHUP | POLLERR | POLLNVAL)) != 0;
}

static void sync_child_resume(pid_t child, struct fg_resume_state *res,
		bool allow_clear, bool immediate_clear)
{
	pid_t fg;
	struct timespec now;

	if (tty_is_hungup())
		return;
	fg = tcgetpgrp(STDIN_FILENO);
	if (fg <= 0)
		return;

	if (fg == getpgrp() || fg == child) {
		if (!allow_clear || shutting_down)
			return;
		if (res->saved_mode != RESUME_NONE || res->tracked_fg != 0) {
			/* Immediate clear when bash explicitly signals PROMPT_COMMAND;
			 * debounced (~1.5s) in unhooked fallback mode for shutdown safety. */
			if (immediate_clear || ++res->clear_ticks >= 3)
				clear_resume_state(res);
		}
		return;
	}

	res->clear_ticks = 0;

	if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
		return;

	if (fg != res->tracked_fg) {
		res->tracked_fg = fg;
		res->since = now;
		res->is_tui = false;
		res->shortcut_recorded = false;
		if (res->saved_mode != RESUME_NONE) {
			unlink(res->argv_path);
			unlink(res->mode_path);
			unlink(res->env_path);
			res->saved_mode = RESUME_NONE;
		}
	}

	struct termios tio;
	bool is_tui = (tcgetattr(STDIN_FILENO, &tio) == 0) &&
		((tio.c_lflag & ICANON) == 0);
	res->is_tui = is_tui;
	long long dwell_ms = elapsed_ms_since(&res->since, &now);
	long long need_ms = (long long)get_resume_dwell_sec() * 1000LL;
	enum resume_mode want = (is_tui && dwell_ms >= need_ms) ?
		RESUME_AUTO : RESUME_HINT;

	if (want == res->saved_mode)
		return;

	size_t cmd_len = 0;
	uint8_t *cmd = read_proc_blob(fg, "cmdline", 65536, &cmd_len);
	if (!cmd)
		return;
	/* Ensure trailing NUL for safe arg0 inspection and NUL-delimited file */
	if (cmd[cmd_len - 1] != '\0') {
		uint8_t *grown = realloc(cmd, cmd_len + 1);
		if (!grown) {
			free(cmd);
			return;
		}
		cmd = grown;
		cmd[cmd_len++] = '\0';
	}
	if (is_power_command((const char *)cmd)) {
		free(cmd);
		clear_resume_state(res);
		return;
	}

	bool ok = write_file_atomic_mode(res->argv_path, cmd, cmd_len, 0600);
	if (!ok) {
		free(cmd);
		return;
	}

	if (want == RESUME_AUTO) {
		save_resume_env(fg, res->env_path);
		if (!res->shortcut_recorded) {
			record_learned_shortcut(child, fg, cmd, cmd_len);
			res->shortcut_recorded = true;
		}
	} else {
		unlink(res->env_path);
	}
	free(cmd);

	const char *mode_str = (want == RESUME_AUTO) ? "auto\n" : "hint\n";
	if (write_file_atomic(res->mode_path, mode_str, strlen(mode_str)))
		res->saved_mode = want;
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
	if (write_file_atomic(cwd_path, current, (size_t)n + 1))
		notify_launcher();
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
	char fg_path[PATH_MAX];
	char saved_cwd[PATH_MAX] = "";
	char last_fg[64] = "";
	struct fg_resume_state resume = {0};
	char *raw_argv = NULL;
	char **cmd_argv = NULL;
	struct sigaction sa = {0};

	if (argc == 3 && strcmp(argv[1], "--save-env") == 0)
		return run_save_env(argv[2]);
	if (argc == 3 && strcmp(argv[1], "--load-env") == 0)
		return run_load_env_file(argv[2], "env.enc");
	if (argc == 3 && strcmp(argv[1], "--load-resume-env") == 0)
		return run_load_env_file(argv[2], "resume-env.enc");

	if (argc != 2 || !argv[1][0]) {
		fprintf(stderr, "Usage: card-run <card-id>\n");
		return 2;
	}

	sa.sa_handler = handle_shutdown;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);

	if (pipe(event_pipe) == 0) {
		for (int i = 0; i < 2; i++) {
			int fl = fcntl(event_pipe[i], F_GETFL, 0);
			if (fl >= 0)
				fcntl(event_pipe[i], F_SETFL, fl | O_NONBLOCK);
			fcntl(event_pipe[i], F_SETFD, FD_CLOEXEC);
		}
		struct sigaction ev = {0};
		sigemptyset(&ev.sa_mask);
		ev.sa_handler = handle_sigchld;
		ev.sa_flags = SA_NOCLDSTOP;
		sigaction(SIGCHLD, &ev, NULL);

		ev.sa_flags = 0;
		ev.sa_handler = handle_sigusr1;
		sigaction(SIGUSR1, &ev, NULL);

		ev.sa_handler = handle_sigusr2;
		sigaction(SIGUSR2, &ev, NULL);
	}

	signal(SIGINT, SIG_IGN);
	signal(SIGQUIT, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);

	if (snprintf(card_dir, sizeof(card_dir), "%s/cards/%s",
			state_dir(), argv[1]) >= (int)sizeof(card_dir) ||
	    snprintf(argv_path, sizeof(argv_path), "%s/argv",
			card_dir) >= (int)sizeof(argv_path) ||
	    snprintf(cwd_path, sizeof(cwd_path), "%s/cwd",
			card_dir) >= (int)sizeof(cwd_path) ||
	    snprintf(resume.argv_path, sizeof(resume.argv_path), "%s/resume-argv",
			card_dir) >= (int)sizeof(resume.argv_path) ||
	    snprintf(resume.mode_path, sizeof(resume.mode_path), "%s/resume-mode",
			card_dir) >= (int)sizeof(resume.mode_path) ||
	    snprintf(resume.env_path, sizeof(resume.env_path), "%s/resume-env.enc",
			card_dir) >= (int)sizeof(resume.env_path)) {
		hold_dead_card("card state path too long");
		return 1;
	}

	if (!load_argv(argv_path, &raw_argv, &cmd_argv)) {
		hold_dead_card("failed to load card command specification");
		return 1;
	}

	runtime_fg_path(argv[1], fg_path, sizeof(fg_path));
	setenv("CARDDECK_CARD_ID", argv[1], 1);
	setenv("CARDDECK_CARD_DIR", card_dir, 1);
	char runner_pid[32];
	snprintf(runner_pid, sizeof(runner_pid), "%ld", (long)getpid());
	setenv("CARDDECK_RUNNER_PID", runner_pid, 1);

	bool is_shell = is_interactive_shell_argv(cmd_argv);

	while (!shutting_down) {
		pid_t child;
		int status = 0;
		unsigned int cwd_ticks = 0;
		bool hook_active = false;
		unsigned int settle_step = 0;
		static const int settle_delays[3] = {120, 250, 450};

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

		char init_label[64] = "";
		if (format_argv_label(cmd_argv, init_label, sizeof(init_label)))
			write_fg_label(fg_path, init_label, last_fg, sizeof(last_fg));

		child = fork();
		if (child < 0) {
			fprintf(stderr, "card-run: fork failed: %s\n", strerror(errno));
			if (!wait_for_restart_or_close())
				break;
			continue;
		}
		if (child == 0) {
			char launch_env[PATH_MAX];
			signal(SIGINT, SIG_DFL);
			signal(SIGQUIT, SIG_DFL);
			signal(SIGTERM, SIG_DFL);
			signal(SIGHUP, SIG_DFL);
			signal(SIGCHLD, SIG_DFL);
			signal(SIGPIPE, SIG_DFL);
			signal(SIGUSR1, SIG_DFL);
			signal(SIGUSR2, SIG_DFL);
			if (snprintf(launch_env, sizeof(launch_env), "%s/launch-env.enc",
					card_dir) < (int)sizeof(launch_env))
				apply_launch_env(launch_env);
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
				sync_child_resume(child, &resume, false, false);
				kill(child, SIGTERM);
				for (int i = 0; i < 10; i++) {
					if (waitpid(child, &status, WNOHANG) == child)
						break;
					struct timespec ts = {0, 50000000L};
					nanosleep(&ts, NULL);
				}
				break;
			}

			int timeout = -1;
			if (!is_shell) {
				timeout = -1;
			} else if (!hook_active) {
				timeout = 500;
			} else if (settle_step > 0 && settle_step <= 3) {
				timeout = settle_delays[settle_step - 1];
			} else if (resume.tracked_fg != 0 && resume.is_tui &&
					resume.saved_mode == RESUME_HINT) {
				struct timespec now;
				if (clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
					long long rem = (long long)get_resume_dwell_sec() * 1000LL -
						elapsed_ms_since(&resume.since, &now);
					if (rem < 20)
						rem = 20;
					if (rem > 3600000)
						rem = 3600000;
					timeout = (int)rem;
				}
			}

			if (event_pipe[0] >= 0) {
				struct pollfd pfd = {event_pipe[0], POLLIN, 0};
				int pr = poll(&pfd, 1, timeout);

				if (pr > 0 && (pfd.revents & POLLIN)) {
					char evs[64];
					bool got_prompt = false;
					bool got_preexec = false;
					ssize_t nr;

					while ((nr = read(event_pipe[0], evs, sizeof(evs))) > 0) {
						for (ssize_t i = 0; i < nr; i++) {
							if (evs[i] == 'P') {
								got_prompt = true;
								got_preexec = false;
							} else if (evs[i] == 'R') {
								got_preexec = true;
							}
						}
					}
					if (got_prompt || got_preexec)
						hook_active = true;
					if (got_prompt && !shutting_down) {
						settle_step = 0;
						sync_child_cwd(child, cwd_path, saved_cwd, sizeof(saved_cwd));
						sync_child_fg(child, fg_path, last_fg, sizeof(last_fg));
						sync_child_resume(child, &resume, true, true);
					}
					if (got_preexec && !shutting_down) {
						settle_step = 1;
						sync_child_fg(child, fg_path, last_fg, sizeof(last_fg));
						sync_child_resume(child, &resume, false, false);
					}
				} else if (pr == 0 && !shutting_down) {
					if (!hook_active) {
						sync_child_fg(child, fg_path, last_fg, sizeof(last_fg));
						sync_child_resume(child, &resume, true, false);
						if (++cwd_ticks >= 4) {
							cwd_ticks = 0;
							sync_child_cwd(child, cwd_path, saved_cwd, sizeof(saved_cwd));
						}
					} else if (settle_step > 0) {
						sync_child_fg(child, fg_path, last_fg, sizeof(last_fg));
						sync_child_resume(child, &resume, false, false);
						if (resume.saved_mode == RESUME_AUTO ||
								(resume.tracked_fg != 0 && resume.is_tui))
							settle_step = 0;
						else if (++settle_step > 3)
							settle_step = 0;
					} else {
						/* One-shot TUI dwell timer fired */
						sync_child_fg(child, fg_path, last_fg, sizeof(last_fg));
						sync_child_resume(child, &resume, false, false);
					}
				}
			} else {
				struct timespec ts = {0, 500000000L};
				nanosleep(&ts, NULL);
			}
		}

		if (shutting_down)
			break;

		if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
			break;

		if (WIFEXITED(status)) {
			char dead_label[64];
			snprintf(dead_label, sizeof(dead_label), "[exited %d] %s",
				WEXITSTATUS(status), cmd_argv[0]);
			write_fg_label(fg_path, dead_label, last_fg, sizeof(last_fg));
			fprintf(stderr, "\r\n\033[1;31m[CardDeck: '%s' exited with status %d]\033[0m\r\n",
				cmd_argv[0], WEXITSTATUS(status));
		} else if (WIFSIGNALED(status)) {
			int sig = WTERMSIG(status);
			if (sig == SIGTERM || sig == SIGHUP)
				break;
			char dead_label[64];
			snprintf(dead_label, sizeof(dead_label), "[signal %d] %s",
				sig, cmd_argv[0]);
			write_fg_label(fg_path, dead_label, last_fg, sizeof(last_fg));
			fprintf(stderr, "\r\n\033[1;31m[CardDeck: '%s' terminated by signal %d]\033[0m\r\n",
				cmd_argv[0], sig);
		}
		fprintf(stderr, "\033[33mPress Enter to restart, or Alt+Q to close this card.\033[0m\r\n");
		fflush(stderr);

		if (!wait_for_restart_or_close())
			break;
	}

	unlink(fg_path);
	if (event_pipe[0] >= 0)
		close(event_pipe[0]);
	if (event_pipe[1] >= 0)
		close(event_pipe[1]);
	free(cmd_argv);
	free(raw_argv);
	return 0;
}
