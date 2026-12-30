#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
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

#define BTOP_BUTTON_ROW 18
#define BTOP_BUTTON_FIRST_COLUMN 3
#define BTOP_BUTTON_LAST_COLUMN 15
#define CARD_LIST_HEADER_ROW 20
#define CARD_LIST_FIRST_ROW 21
#define CARD_LIST_MAX_VISIBLE 9
#define MAX_MANAGED_CARDS 128

struct cpu_times {
	uint64_t total;
	uint64_t idle;
};

struct memory_info {
	uint64_t total;
	uint64_t free;
	uint64_t available;
	double used_percent;
};

struct card_entry {
	unsigned long id;
	char title[128];
	char singleton[64];
	pid_t pid;
	int wm_slot;
	bool pending_reap;
	struct timespec reaped_at;
};

static volatile sig_atomic_t running = 1;
static int sigchld_pipe[2] = {-1, -1};

static void stop_launcher(int signal_number)
{
	(void)signal_number;
	running = 0;
}

static void handle_sigchld(int signal_number)
{
	int saved = errno;
	char byte = 1;

	(void)signal_number;
	if (sigchld_pipe[1] >= 0) {
		ssize_t ignored = write(sigchld_pipe[1], &byte, 1);
		(void)ignored;
	}
	errno = saved;
}

static bool read_cpu_times(FILE *file, struct cpu_times *times)
{
	uint64_t user, nice, system, idle, iowait, irq, softirq, steal;

	if (fscanf(file, "cpu %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64
			" %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64,
			&user, &nice, &system, &idle, &iowait, &irq, &softirq,
			&steal) != 8)
		return false;

	times->total = user + nice + system + idle + iowait + irq + softirq + steal;
	times->idle = idle + iowait;
	return true;
}

static bool cpu_usage(const struct cpu_times *previous,
		const struct cpu_times *current, double *percent)
{
	if (current->total <= previous->total || current->idle < previous->idle)
		return false;

	uint64_t total = current->total - previous->total;
	uint64_t idle = current->idle - previous->idle;
	if (idle > total)
		return false;

	*percent = 100.0 * (double)(total - idle) / (double)total;
	return true;
}

static bool memory_usage(FILE *file, struct memory_info *memory)
{
	char line[256], key[64];
	uint64_t value, total = 0, free_memory = 0, available = 0;
	bool have_free = false, have_available = false;

	while (fgets(line, sizeof(line), file)) {
		if (sscanf(line, "%63[^:]: %" SCNu64, key, &value) != 2)
			continue;
		if (strcmp(key, "MemTotal") == 0)
			total = value;
		else if (strcmp(key, "MemFree") == 0) {
			free_memory = value;
			have_free = true;
		} else if (strcmp(key, "MemAvailable") == 0) {
			available = value;
			have_available = true;
		}
	}
	if (!total || !have_free || !have_available)
		return false;

	if (available > total)
		available = total;
	if (free_memory > total)
		free_memory = total;
	memory->total = total;
	memory->free = free_memory;
	memory->available = available;
	memory->used_percent = 100.0 * (double)(total - available) / (double)total;
	return true;
}

static void get_uptime(char *buffer, size_t size)
{
	FILE *file = fopen("/proc/uptime", "r");
	double seconds;

	if (!file) {
		snprintf(buffer, size, "--");
		return;
	}
	int result = fscanf(file, "%lf", &seconds);
	fclose(file);
	if (result != 1 || seconds < 0) {
		snprintf(buffer, size, "--");
		return;
	}
	uint64_t minutes = (uint64_t)(seconds / 60);
	snprintf(buffer, size, "%" PRIu64 "d %02" PRIu64 ":%02" PRIu64,
			minutes / 1440, (minutes / 60) % 24, minutes % 60);
}

static void get_load(char *buffer, size_t size)
{
	FILE *file = fopen("/proc/loadavg", "r");
	double one, five, fifteen;

	if (!file) {
		snprintf(buffer, size, "--");
		return;
	}
	int result = fscanf(file, "%lf %lf %lf", &one, &five, &fifteen);
	fclose(file);
	if (result != 3)
		snprintf(buffer, size, "--");
	else
		snprintf(buffer, size, "%.2f  %.2f  %.2f (1 / 5 / 15 min)",
				one, five, fifteen);
}

static void get_time(char *buffer, size_t size)
{
	time_t now = time(NULL);
	struct tm local;

	if (now == (time_t)-1 || !localtime_r(&now, &local) ||
			!strftime(buffer, size, "%a %b %d %H:%M:%S %Z %Y", &local))
		snprintf(buffer, size, "--");
}

static void trim(char *text)
{
	char *start = text;
	size_t length;

	while (isspace((unsigned char)*start))
		start++;
	if (start != text)
		memmove(text, start, strlen(start) + 1);
	length = strlen(text);
	while (length && isspace((unsigned char)text[length - 1]))
		text[--length] = '\0';
}

static bool read_cpu_model(FILE *file, char *buffer, size_t size)
{
	char line[512];
	bool have_fallback = false;

	while (fgets(line, sizeof(line), file)) {
		char *value = strchr(line, ':');

		if (!value)
			continue;
		*value++ = '\0';
		trim(line);
		trim(value);
		if (!*value)
			continue;
		if (strcmp(line, "model name") == 0) {
			snprintf(buffer, size, "%s", value);
			return true;
		}
		if (!have_fallback &&
				(strcmp(line, "Hardware") == 0 ||
				 strcmp(line, "Processor") == 0 ||
				 strcmp(line, "system type") == 0 ||
				 strcmp(line, "cpu model") == 0)) {
			snprintf(buffer, size, "%s", value);
			have_fallback = true;
		}
	}
	return have_fallback;
}

static void get_hardware(char *buffer, size_t size)
{
	char model[160] = "";
	FILE *file = fopen("/sys/firmware/devicetree/base/model", "r");

	if (file) {
		if (fgets(model, sizeof(model), file))
			trim(model);
		fclose(file);
	}
	if (!*model && (file = fopen("/proc/cpuinfo", "r")) != NULL) {
		read_cpu_model(file, model, sizeof(model));
		fclose(file);
	}
	if (!*model && (file = fopen("/sys/class/dmi/id/product_name", "r")) != NULL) {
		if (fgets(model, sizeof(model), file))
			trim(model);
		fclose(file);
	}
	if (!*model)
		snprintf(model, sizeof(model), "unknown");

	long cpus = sysconf(_SC_NPROCESSORS_ONLN);
	if (cpus > 0)
		snprintf(buffer, size, "%s (%ld CPU%s online)",
				model, cpus, cpus == 1 ? "" : "s");
	else
		snprintf(buffer, size, "%s", model);
}

static const char *get_state_dir(void)
{
	const char *env = getenv("CARDDECK_STATE_DIR");

	return (env && *env) ? env : "/var/lib/carddeck";
}

static const char *get_card_run_bin(void)
{
	const char *env = getenv("CARDDECK_CARD_RUN");

	return (env && *env) ? env : "card-run";
}

static void get_socket_path(char *buf, size_t size)
{
	const char *env = getenv("CARDDECK_SOCKET");

	if (env && *env) {
		snprintf(buf, size, "%s", env);
		return;
	}
	const char *rt = getenv("XDG_RUNTIME_DIR");
	if (rt && *rt)
		snprintf(buf, size, "%s/card-launcher.sock", rt);
	else
		snprintf(buf, size, "/tmp/card-launcher.sock");
}

static long get_reap_debounce_ms(void)
{
	const char *env = getenv("CARDDECK_REAP_DEBOUNCE_MS");

	if (env && *env) {
		char *end = NULL;
		long val = strtol(env, &end, 10);
		if (end != env && val >= 0 && val <= 5000)
			return val;
	}
	return 50;
}

static bool mkdir_p(const char *path)
{
	char tmp[PATH_MAX];
	size_t len;

	if (snprintf(tmp, sizeof(tmp), "%s", path) >= (int)sizeof(tmp))
		return false;
	len = strlen(tmp);
	while (len > 1 && tmp[len - 1] == '/')
		tmp[--len] = '\0';
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
				return false;
			*p = '/';
		}
	}
	return mkdir(tmp, 0755) == 0 || errno == EEXIST;
}

static bool write_file_atomic(const char *path, const void *data, size_t len)
{
	char tmp[PATH_MAX];
	const unsigned char *bytes = (const unsigned char *)data;
	size_t written = 0;
	int fd;

	if (snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid()) >=
			(int)sizeof(tmp))
		return false;
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return false;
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

static bool read_line_file(const char *path, char *buf, size_t size)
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

static void remove_card_dir(unsigned long id)
{
	char dir[PATH_MAX];
	char file[PATH_MAX];
	static const char *const names[] = {
		"title", "argv", "cwd", "singleton", "env.enc",
		"resume-argv", "resume-mode", "resume-env.enc"
	};

	if (snprintf(dir, sizeof(dir), "%s/cards/%lu",
			get_state_dir(), id) >= (int)sizeof(dir))
		return;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (snprintf(file, sizeof(file), "%s/%s", dir, names[i]) < (int)sizeof(file))
			unlink(file);
	}
	rmdir(dir);
}

static unsigned long allocate_card_id(void)
{
	char path[PATH_MAX];
	char line[64];
	unsigned long id = 1;

	mkdir_p(get_state_dir());
	if (snprintf(path, sizeof(path), "%s/next-id", get_state_dir()) >= (int)sizeof(path))
		return 1;
	if (read_line_file(path, line, sizeof(line))) {
		unsigned long parsed = strtoul(line, NULL, 10);
		if (parsed > 0)
			id = parsed;
	}
	snprintf(line, sizeof(line), "%lu\n", id + 1);
	write_file_atomic(path, line, strlen(line));
	return id;
}

static void save_deck(const struct card_entry *cards, size_t count)
{
	char path[PATH_MAX];
	char buf[MAX_MANAGED_CARDS * 24];
	size_t used = 0;

	mkdir_p(get_state_dir());
	if (snprintf(path, sizeof(path), "%s/deck", get_state_dir()) >= (int)sizeof(path))
		return;
	for (size_t i = 0; i < count; i++) {
		int n = snprintf(buf + used, sizeof(buf) - used, "%lu\n", cards[i].id);
		if (n < 0 || (size_t)n >= sizeof(buf) - used)
			break;
		used += (size_t)n;
	}
	write_file_atomic(path, buf, used);
}

static bool write_card_spec(unsigned long id, const char *title,
		const char *singleton, const char *cwd,
		char *const *argv, size_t argc)
{
	char dir[PATH_MAX];
	char path[PATH_MAX];
	char line[PATH_MAX];
	size_t total = 0;
	char *blob;

	if (snprintf(dir, sizeof(dir), "%s/cards/%lu",
			get_state_dir(), id) >= (int)sizeof(dir))
		return false;
	if (!mkdir_p(dir))
		return false;

	if (snprintf(path, sizeof(path), "%s/title", dir) >= (int)sizeof(path))
		return false;
	snprintf(line, sizeof(line), "%s\n", (title && *title) ? title : "CardDeck-Card");
	if (!write_file_atomic(path, line, strlen(line)))
		return false;

	if (snprintf(path, sizeof(path), "%s/cwd", dir) >= (int)sizeof(path))
		return false;
	if (!cwd || !*cwd) {
		cwd = getenv("HOME");
		if (!cwd || !*cwd)
			cwd = "/";
	}
	snprintf(line, sizeof(line), "%s\n", cwd);
	if (!write_file_atomic(path, line, strlen(line)))
		return false;

	if (singleton && *singleton) {
		if (snprintf(path, sizeof(path), "%s/singleton", dir) < (int)sizeof(path)) {
			snprintf(line, sizeof(line), "%s\n", singleton);
			write_file_atomic(path, line, strlen(line));
		}
	}

	for (size_t i = 0; i < argc; i++)
		total += strlen(argv[i]) + 1;
	if (total == 0)
		return false;
	blob = malloc(total);
	if (!blob)
		return false;
	size_t off = 0;
	for (size_t i = 0; i < argc; i++) {
		size_t n = strlen(argv[i]) + 1;
		memcpy(blob + off, argv[i], n);
		off += n;
	}
	bool ok = false;
	if (snprintf(path, sizeof(path), "%s/argv", dir) < (int)sizeof(path))
		ok = write_file_atomic(path, blob, total);
	free(blob);
	return ok;
}

static int run_wm_sync(const char *cmd, const char *arg)
{
	pid_t pid = fork();
	int status = 0;

	if (pid < 0)
		return -1;
	if (pid == 0) {
		int devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			dup2(devnull, STDOUT_FILENO);
			dup2(devnull, STDERR_FILENO);
			if (devnull > 2)
				close(devnull);
		}
		if (arg)
			execlp("carddeck-wm", "carddeck-wm", cmd, arg, (char *)NULL);
		else
			execlp("carddeck-wm", "carddeck-wm", cmd, (char *)NULL);
		_exit(127);
	}
	while (waitpid(pid, &status, 0) < 0) {
		if (errno == EINTR) {
			if (!running) {
				kill(pid, SIGTERM);
				waitpid(pid, &status, 0);
				return -1;
			}
			continue;
		}
		return -1;
	}
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static pid_t spawn_card_terminal(unsigned long id, const char *title)
{
	char id_str[32];
	pid_t pid;

	snprintf(id_str, sizeof(id_str), "%lu", id);
	pid = fork();
	if (pid == 0) {
		int devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			dup2(devnull, STDOUT_FILENO);
			dup2(devnull, STDERR_FILENO);
			if (devnull > 2)
				close(devnull);
		}
		signal(SIGINT, SIG_DFL);
		signal(SIGTERM, SIG_DFL);
		signal(SIGHUP, SIG_DFL);
		signal(SIGCHLD, SIG_DFL);
		execlp("carddeck-wm", "carddeck-wm", "spawn", id_str,
			(title && *title) ? title : "CardDeck-Card",
			"--", get_card_run_bin(), id_str, (char *)NULL);
		_exit(127);
	}
	return pid;
}

struct deck_manager {
	struct card_entry cards[MAX_MANAGED_CARDS];
	size_t count;
	unsigned long display_ids[CARD_LIST_MAX_VISIBLE];
	int display_slots[CARD_LIST_MAX_VISIBLE];
	size_t display_count;
	bool focused;
	bool slots_dirty;
	bool cards_dirty;
};

static bool deck_open_card(struct deck_manager *deck, const char *singleton,
		const char *title, const char *cwd,
		char *const *argv, size_t argc)
{
	if (!argv || argc == 0 || !argv[0] || !*argv[0])
		return false;

	if (singleton && *singleton) {
		for (size_t i = 0; i < deck->count; i++) {
			if (deck->cards[i].pid > 0 && !deck->cards[i].pending_reap &&
					strcmp(deck->cards[i].singleton, singleton) == 0) {
				char id_str[32];
				snprintf(id_str, sizeof(id_str), "%lu", deck->cards[i].id);
				return run_wm_sync("focus", id_str) == 0;
			}
		}
	}

	if (deck->count >= MAX_MANAGED_CARDS)
		return false;

	unsigned long id = allocate_card_id();
	if (!write_card_spec(id, title, singleton, cwd, argv, argc))
		return false;

	pid_t pid = spawn_card_terminal(id, title);
	if (pid <= 0) {
		remove_card_dir(id);
		return false;
	}

	struct card_entry *entry = &deck->cards[deck->count++];
	memset(entry, 0, sizeof(*entry));
	entry->id = id;
	snprintf(entry->title, sizeof(entry->title), "%s",
		(title && *title) ? title : "CardDeck-Card");
	if (singleton && *singleton)
		snprintf(entry->singleton, sizeof(entry->singleton), "%s", singleton);
	entry->pid = pid;
	save_deck(deck->cards, deck->count);
	return true;
}

static void seed_factory_deck_if_fresh(void)
{
	char deck_path[PATH_MAX];
	const char *shell = access("/bin/bash", X_OK) == 0 ? "/bin/bash" : "/bin/sh";
	char *const shell_argv[] = {(char *)shell, "-l"};

	if (getenv("CARDDECK_NO_FACTORY_SEED"))
		return;
	if (snprintf(deck_path, sizeof(deck_path), "%s/deck", get_state_dir()) >=
			(int)sizeof(deck_path))
		return;
	if (access(deck_path, F_OK) == 0 || errno != ENOENT)
		return;

	unsigned long id = allocate_card_id();
	if (!write_card_spec(id, "CardDeck-Shell", NULL, NULL,
			shell_argv, sizeof(shell_argv) / sizeof(shell_argv[0])))
		return;

	struct card_entry seed = {0};
	seed.id = id;
	save_deck(&seed, 1);
}

static void restore_persisted_deck(struct deck_manager *deck)
{
	char deck_path[PATH_MAX];
	FILE *file;
	char line[64];
	size_t restored = 0;

	seed_factory_deck_if_fresh();
	if (snprintf(deck_path, sizeof(deck_path), "%s/deck", get_state_dir()) >=
			(int)sizeof(deck_path))
		return;
	file = fopen(deck_path, "r");
	if (!file)
		return;

	while (running && deck->count < MAX_MANAGED_CARDS &&
			fgets(line, sizeof(line), file)) {
		char *end = NULL;
		unsigned long id = strtoul(line, &end, 10);
		char path[PATH_MAX];
		char title[128] = "CardDeck-Card";
		char singleton[64] = "";

		if (end == line || id == 0)
			continue;
		if (snprintf(path, sizeof(path), "%s/cards/%lu/argv",
				get_state_dir(), id) >= (int)sizeof(path) ||
		    access(path, R_OK) != 0)
			continue;
		if (snprintf(path, sizeof(path), "%s/cards/%lu/title",
				get_state_dir(), id) < (int)sizeof(path))
			read_line_file(path, title, sizeof(title));
		if (snprintf(path, sizeof(path), "%s/cards/%lu/singleton",
				get_state_dir(), id) < (int)sizeof(path))
			read_line_file(path, singleton, sizeof(singleton));

		pid_t pid = spawn_card_terminal(id, title);
		if (pid <= 0)
			continue;

		struct card_entry *entry = &deck->cards[deck->count++];
		memset(entry, 0, sizeof(*entry));
		entry->id = id;
		snprintf(entry->title, sizeof(entry->title), "%s", title);
		snprintf(entry->singleton, sizeof(entry->singleton), "%s", singleton);
		entry->pid = pid;
		restored++;

		char id_str[32];
		snprintf(id_str, sizeof(id_str), "%lu", id);
		run_wm_sync("wait", id_str);
	}
	fclose(file);

	if (restored > 0 && running)
		run_wm_sync("focus-launcher", NULL);
}

static void reap_children(struct deck_manager *deck)
{
	char drain[64];
	int status;
	pid_t pid;

	if (sigchld_pipe[0] >= 0) {
		while (read(sigchld_pipe[0], drain, sizeof(drain)) > 0)
			;
	}
	while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
		for (size_t i = 0; i < deck->count; i++) {
			if (deck->cards[i].pid == pid) {
				deck->cards[i].pid = 0;
				deck->cards[i].pending_reap = true;
				clock_gettime(CLOCK_MONOTONIC, &deck->cards[i].reaped_at);
				break;
			}
		}
	}
}

static long elapsed_ms(const struct timespec *from, const struct timespec *to)
{
	return (to->tv_sec - from->tv_sec) * 1000L +
		(to->tv_nsec - from->tv_nsec) / 1000000L;
}

static bool has_pending_reap(const struct deck_manager *deck)
{
	for (size_t i = 0; i < deck->count; i++) {
		if (deck->cards[i].pending_reap)
			return true;
	}
	return false;
}

static void process_pending_reaps(struct deck_manager *deck)
{
	struct timespec now;
	long debounce = get_reap_debounce_ms();
	bool any_ready = false;

	if (!running || !has_pending_reap(deck))
		return;
	if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
		return;
	for (size_t i = 0; i < deck->count; i++) {
		if (deck->cards[i].pending_reap &&
				elapsed_ms(&deck->cards[i].reaped_at, &now) >= debounce) {
			any_ready = true;
			break;
		}
	}
	if (!any_ready)
		return;

	bool wm_alive = (run_wm_sync("ping", NULL) == 0);
	if (!running)
		return;

	bool changed = false;
	size_t dst = 0;
	for (size_t i = 0; i < deck->count; i++) {
		if (deck->cards[i].pending_reap &&
				elapsed_ms(&deck->cards[i].reaped_at, &now) >= debounce) {
			if (wm_alive) {
				remove_card_dir(deck->cards[i].id);
				changed = true;
				continue;
			}
			deck->cards[i].pending_reap = false;
		}
		if (dst != i)
			deck->cards[dst] = deck->cards[i];
		dst++;
	}
	deck->count = dst;
	if (changed)
		save_deck(deck->cards, deck->count);
}

static int setup_ipc_socket(const char *sock_path)
{
	struct sockaddr_un addr;
	int fd;

	size_t sock_len = strlen(sock_path);

	if (sock_len >= sizeof(addr.sun_path))
		return -1;
	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;
	int flags = fcntl(fd, F_GETFL, 0);
	if (flags >= 0)
		fcntl(fd, F_SETFL, flags | O_NONBLOCK);
	fcntl(fd, F_SETFD, FD_CLOEXEC);

	unlink(sock_path);
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	memcpy(addr.sun_path, sock_path, sock_len + 1);
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
			listen(fd, 16) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static void handle_ipc_clients(int ipc_fd, struct deck_manager *deck)
{
	while (running) {
		int client = accept(ipc_fd, NULL, NULL);
		char buf[8192];
		size_t total = 0;

		if (client < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK)
				break;
			if (errno == EINTR)
				continue;
			break;
		}

		struct pollfd pfd = {client, POLLIN, 0};
		while (total + 1 < sizeof(buf)) {
			int pr = poll(&pfd, 1, 500);
			if (pr <= 0)
				break;
			ssize_t n = read(client, buf + total, sizeof(buf) - 1 - total);
			if (n <= 0)
				break;
			total += (size_t)n;
		}
		buf[total] = '\0';

		bool ok = false;
		if (total >= 6 && memcmp(buf, "NOTIFY", 6) == 0 &&
				(total == 6 || buf[6] == '\0' || buf[6] == '\n')) {
			ok = true;
			deck->cards_dirty = true;
		} else if (total > 5 && memcmp(buf, "OPEN\0", 5) == 0) {
			char *fields[128];
			size_t nf = 0;
			size_t pos = 5;

			while (pos < total && nf < sizeof(fields) / sizeof(fields[0])) {
				fields[nf++] = buf + pos;
				pos += strlen(buf + pos) + 1;
			}
			if (nf >= 4) {
				ok = deck_open_card(deck, fields[0], fields[1], fields[2],
					&fields[3], nf - 3);
				if (ok) {
					deck->slots_dirty = true;
					deck->cards_dirty = true;
				}
			}
		}
		const char *reply = ok ? "OK\n" : "ERR\n";
		ssize_t ignored = send(client, reply, strlen(reply), MSG_NOSIGNAL);
		(void)ignored;
		close(client);
	}
}

static int run_client_open(int argc, char **argv)
{
	const char *singleton = "";
	const char *title = "CardDeck-Card";
	const char *cwd = "";
	int cmd_index = -1;

	for (int i = 2; i < argc; i++) {
		if (strcmp(argv[i], "--") == 0) {
			cmd_index = i + 1;
			break;
		}
		if (strcmp(argv[i], "--singleton") == 0 && i + 1 < argc)
			singleton = argv[++i];
		else if (strcmp(argv[i], "--title") == 0 && i + 1 < argc)
			title = argv[++i];
		else if (strcmp(argv[i], "--cwd") == 0 && i + 1 < argc)
			cwd = argv[++i];
		else {
			cmd_index = i;
			break;
		}
	}
	if (cmd_index < 0 || cmd_index >= argc) {
		fprintf(stderr, "Usage: card-launcher --open [--singleton KEY] [--title TITLE] [--cwd DIR] -- CMD [ARGS...]\n");
		return 2;
	}

	char sock_path[PATH_MAX];
	struct sockaddr_un addr;
	int fd;

	get_socket_path(sock_path, sizeof(sock_path));
	size_t sock_len = strlen(sock_path);
	if (sock_len >= sizeof(addr.sun_path))
		return 1;
	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return 1;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	memcpy(addr.sun_path, sock_path, sock_len + 1);
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		close(fd);
		return 1;
	}

	char buf[8192];
	size_t off = 0;
	const char *header[4] = {"OPEN", singleton, title, cwd};
	for (int i = 0; i < 4; i++) {
		size_t n = strlen(header[i]) + 1;
		if (off + n > sizeof(buf)) {
			close(fd);
			return 1;
		}
		memcpy(buf + off, header[i], n);
		off += n;
	}
	for (int i = cmd_index; i < argc; i++) {
		size_t n = strlen(argv[i]) + 1;
		if (off + n > sizeof(buf)) {
			close(fd);
			return 1;
		}
		memcpy(buf + off, argv[i], n);
		off += n;
	}

	size_t sent = 0;
	while (sent < off) {
		ssize_t n = write(fd, buf + sent, off - sent);
		if (n <= 0) {
			close(fd);
			return 1;
		}
		sent += (size_t)n;
	}
	shutdown(fd, SHUT_WR);

	char reply[16] = "";
	ssize_t n = read(fd, reply, sizeof(reply) - 1);
	close(fd);
	return (n >= 2 && strncmp(reply, "OK", 2) == 0) ? 0 : 1;
}

struct input_parser {
	unsigned int state;
	size_t length;
	char mouse[48];
};

enum input_action {
	INPUT_NONE = 0,
	INPUT_OPEN_BTOP,
	INPUT_CLICK_ROW,
	INPUT_PRESS_SLOT,
	INPUT_FOCUS_IN,
	INPUT_FOCUS_OUT,
};

static enum input_action parse_input_action(struct input_parser *parser,
		unsigned char c, int *arg_out)
{
	switch (parser->state) {
	case 0:
		if (c == '\033')
			parser->state = 1;
		else if (c == 'b' || c == 'B')
			return INPUT_OPEN_BTOP;
		else if (c >= '1' && c <= '9') {
			*arg_out = (int)(c - '0');
			return INPUT_PRESS_SLOT;
		}
		break;
	case 1:
		parser->state = c == '[' ? 2 : 0;
		break;
	case 2:
		if (c == '<') {
			parser->state = 3;
			parser->length = 0;
		} else if (c == 'I') {
			parser->state = 0;
			return INPUT_FOCUS_IN;
		} else if (c == 'O') {
			parser->state = 0;
			return INPUT_FOCUS_OUT;
		} else {
			parser->state = 0;
		}
		break;
	case 3:
		if (parser->length + 1 >= sizeof(parser->mouse)) {
			parser->state = 0;
			break;
		}
		parser->mouse[parser->length++] = (char)c;
		if (c == 'M' || c == 'm') {
			unsigned int button, column, row;
			char kind;
			int consumed = 0;

			parser->mouse[parser->length] = '\0';
			parser->state = 0;
			if (sscanf(parser->mouse, "%u;%u;%u%c%n",
					&button, &column, &row, &kind, &consumed) != 4 ||
					(size_t)consumed != parser->length ||
					button != 0 || kind != 'M')
				return INPUT_NONE;
			if (row == BTOP_BUTTON_ROW &&
					column >= BTOP_BUTTON_FIRST_COLUMN &&
					column <= BTOP_BUTTON_LAST_COLUMN)
				return INPUT_OPEN_BTOP;
			if (row >= CARD_LIST_FIRST_ROW &&
					row < CARD_LIST_FIRST_ROW + CARD_LIST_MAX_VISIBLE &&
					column >= 3) {
				*arg_out = (int)(row - CARD_LIST_FIRST_ROW);
				return INPUT_CLICK_ROW;
			}
			return INPUT_NONE;
		}
		if ((c < '0' || c > '9') && c != ';')
			parser->state = 0;
		break;
	}
	return INPUT_NONE;
}

static void refresh_wm_slots(struct deck_manager *deck)
{
	int pipefd[2];
	pid_t pid;

	for (size_t i = 0; i < deck->count; i++)
		deck->cards[i].wm_slot = -1;
	if (deck->count == 0 || pipe(pipefd) != 0)
		return;

	pid = fork();
	if (pid < 0) {
		close(pipefd[0]);
		close(pipefd[1]);
		return;
	}
	if (pid == 0) {
		int devnull = open("/dev/null", O_RDWR);
		close(pipefd[0]);
		dup2(pipefd[1], STDOUT_FILENO);
		close(pipefd[1]);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			dup2(devnull, STDERR_FILENO);
			if (devnull > 2)
				close(devnull);
		}
		execlp("carddeck-wm", "carddeck-wm", "slots", (char *)NULL);
		_exit(127);
	}
	close(pipefd[1]);

	char buf[4096];
	size_t used = 0;
	while (used + 1 < sizeof(buf)) {
		ssize_t n = read(pipefd[0], buf + used, sizeof(buf) - 1 - used);
		if (n <= 0) {
			if (n < 0 && errno == EINTR)
				continue;
			break;
		}
		used += (size_t)n;
	}
	close(pipefd[0]);
	buf[used] = '\0';

	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
		return;

	char *line = buf;
	while (line && *line) {
		char *nl = strchr(line, '\n');
		if (nl)
			*nl = '\0';
		unsigned long id = 0;
		int slot = -1;
		if (sscanf(line, "%lu %d", &id, &slot) == 2 && id > 0 && slot >= 0) {
			for (size_t i = 0; i < deck->count; i++) {
				if (deck->cards[i].id == id) {
					deck->cards[i].wm_slot = slot;
					break;
				}
			}
		}
		line = nl ? nl + 1 : NULL;
	}
}

static void format_short_cwd(const char *cwd, char *out, size_t size)
{
	const char *home = getenv("HOME");

	if (!cwd || !*cwd) {
		out[0] = '\0';
		return;
	}
	if (home && *home) {
		size_t hlen = strlen(home);
		if (strcmp(cwd, home) == 0) {
			snprintf(out, size, "~");
			return;
		}
		if (hlen > 1 && strncmp(cwd, home, hlen) == 0 && cwd[hlen] == '/') {
			snprintf(out, size, "~%s", cwd + hlen);
			return;
		}
	}
	snprintf(out, size, "%s", cwd);
}

static void render_open_cards(struct deck_manager *deck)
{
	size_t order[MAX_MANAGED_CARDS];
	int slots[MAX_MANAGED_CARDS];

	if (deck->slots_dirty) {
		refresh_wm_slots(deck);
		deck->slots_dirty = false;
	}
	deck->cards_dirty = false;
	deck->display_count = 0;

	printf("\033[%d;1H\033[1;33mOpen Cards\033[0m  \033[90mclick or press 1-9\033[0m\033[K\n",
		CARD_LIST_HEADER_ROW);
	if (deck->count == 0) {
		printf("  \033[90m(none — Alt+Enter for shell, b for btop)\033[0m\033[K\033[J");
		fflush(stdout);
		return;
	}

	for (size_t i = 0; i < deck->count; i++) {
		order[i] = i;
		slots[i] = deck->cards[i].wm_slot >= 0 ?
			deck->cards[i].wm_slot : (int)(i + 1);
	}
	/* Insertion sort by live WM/OSD slot number */
	for (size_t i = 1; i < deck->count; i++) {
		size_t key_idx = order[i];
		int key_slot = slots[i];
		size_t j = i;
		while (j > 0 && slots[j - 1] > key_slot) {
			order[j] = order[j - 1];
			slots[j] = slots[j - 1];
			j--;
		}
		order[j] = key_idx;
		slots[j] = key_slot;
	}

	size_t visible = deck->count < CARD_LIST_MAX_VISIBLE ?
		deck->count : CARD_LIST_MAX_VISIBLE;
	for (size_t i = 0; i < visible; i++) {
		const struct card_entry *card = &deck->cards[order[i]];
		const char *rt = getenv("XDG_RUNTIME_DIR");
		char cwd_path[PATH_MAX];
		char fg_path[PATH_MAX];
		char raw_cwd[PATH_MAX] = "";
		char short_cwd[128] = "";
		char fg_label[64] = "";

		deck->display_ids[i] = card->id;
		deck->display_slots[i] = slots[i];
		deck->display_count = i + 1;

		if (snprintf(cwd_path, sizeof(cwd_path), "%s/cards/%lu/cwd",
				get_state_dir(), card->id) < (int)sizeof(cwd_path))
			read_line_file(cwd_path, raw_cwd, sizeof(raw_cwd));
		format_short_cwd(raw_cwd, short_cwd, sizeof(short_cwd));

		if (!rt || !*rt)
			rt = "/tmp";
		if (snprintf(fg_path, sizeof(fg_path), "%s/carddeck-fg-%lu",
				rt, card->id) < (int)sizeof(fg_path))
			read_line_file(fg_path, fg_label, sizeof(fg_label));

		const char *display_name = fg_label[0] ? fg_label : card->title;
		printf("  \033[1;36m[%d]\033[0m %-26.26s \033[90m%s\033[0m\033[K\n",
			slots[i], display_name, short_cwd);
	}
	if (deck->count > visible) {
		printf("  \033[90m... (+%zu more)\033[0m\033[K\n", deck->count - visible);
	}
	printf("\033[J");
	fflush(stdout);
}

static void focus_card_by_id(struct deck_manager *deck, unsigned long id)
{
	for (size_t i = 0; i < deck->count; i++) {
		if (deck->cards[i].id == id &&
				deck->cards[i].pid > 0 && !deck->cards[i].pending_reap) {
			char id_str[32];
			snprintf(id_str, sizeof(id_str), "%lu", id);
			run_wm_sync("focus", id_str);
			return;
		}
	}
}

static void focus_card_by_row(struct deck_manager *deck, int row_idx)
{
	if (row_idx < 0 || (size_t)row_idx >= deck->display_count)
		return;
	focus_card_by_id(deck, deck->display_ids[row_idx]);
}

static void focus_card_by_slot(struct deck_manager *deck, int slot)
{
	for (size_t i = 0; i < deck->display_count; i++) {
		if (deck->display_slots[i] == slot) {
			focus_card_by_id(deck, deck->display_ids[i]);
			return;
		}
	}
}

static void open_btop(struct deck_manager *deck)
{
	char *const btop_argv[] = {"btop"};

	if (deck_open_card(deck, "btop", "CardDeck-btop", NULL, btop_argv, 1)) {
		deck->slots_dirty = true;
		deck->cards_dirty = true;
		if (deck->focused)
			render_open_cards(deck);
	}
}

static void wait_for_events(bool interactive, struct input_parser *parser,
		int ipc_fd, struct deck_manager *deck)
{
	struct timespec start, now;

	if (clock_gettime(CLOCK_MONOTONIC, &start) != 0)
		return;

	while (running) {
		struct pollfd fds[3];
		nfds_t nfds = 0;
		int idx_sig = -1, idx_ipc = -1, idx_in = -1;
		int timeout;
		size_t prev_count = deck->count;

		reap_children(deck);
		process_pending_reaps(deck);
		if (deck->count != prev_count) {
			deck->slots_dirty = true;
			deck->cards_dirty = true;
		}
		if (deck->focused && (deck->slots_dirty || deck->cards_dirty))
			render_open_cards(deck);
		if (!running)
			return;

		if (has_pending_reap(deck)) {
			timeout = 25;
		} else if (!deck->focused) {
			/* Sleep indefinitely when launcher is hidden; zero polling */
			timeout = -1;
		} else {
			long elapsed;
			if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
				return;
			elapsed = elapsed_ms(&start, &now);
			if (elapsed >= 2000)
				return;
			timeout = (int)(2000 - elapsed);
		}

		if (sigchld_pipe[0] >= 0) {
			idx_sig = (int)nfds;
			fds[nfds].fd = sigchld_pipe[0];
			fds[nfds].events = POLLIN;
			fds[nfds].revents = 0;
			nfds++;
		}
		if (ipc_fd >= 0) {
			idx_ipc = (int)nfds;
			fds[nfds].fd = ipc_fd;
			fds[nfds].events = POLLIN;
			fds[nfds].revents = 0;
			nfds++;
		}
		if (interactive) {
			idx_in = (int)nfds;
			fds[nfds].fd = STDIN_FILENO;
			fds[nfds].events = POLLIN;
			fds[nfds].revents = 0;
			nfds++;
		}

		int result = poll(nfds ? fds : NULL, nfds, timeout);
		if (result < 0) {
			if (errno == EINTR)
				continue;
			return;
		}
		if (idx_sig >= 0 && (fds[idx_sig].revents & POLLIN))
			reap_children(deck);
		if (idx_ipc >= 0 && (fds[idx_ipc].revents & POLLIN))
			handle_ipc_clients(ipc_fd, deck);
		if (idx_in >= 0) {
			if (fds[idx_in].revents & POLLIN) {
				unsigned char input[128];
				ssize_t count = read(STDIN_FILENO, input, sizeof(input));
				bool gained_focus = false;

				if (count <= 0)
					return;
				for (ssize_t i = 0; i < count; i++) {
					int arg = 0;
					enum input_action act =
						parse_input_action(parser, input[i], &arg);
					if (act == INPUT_OPEN_BTOP)
						open_btop(deck);
					else if (act == INPUT_CLICK_ROW)
						focus_card_by_row(deck, arg);
					else if (act == INPUT_PRESS_SLOT)
						focus_card_by_slot(deck, arg);
					else if (act == INPUT_FOCUS_IN) {
						deck->focused = true;
						deck->slots_dirty = true;
						deck->cards_dirty = true;
						gained_focus = true;
					} else if (act == INPUT_FOCUS_OUT) {
						deck->focused = false;
						gained_focus = false;
					}
				}
				if (gained_focus)
					return;
			}
			if (fds[idx_in].revents & (POLLERR | POLLHUP | POLLNVAL))
				return;
		}
	}
}

int main(int argc, char **argv)
{
	struct sigaction action = {0};
	struct cpu_times previous = {0};
	struct input_parser parser = {0};
	struct deck_manager deck = {0};
	struct termios original, input_mode;
	bool have_previous = false;
	bool interactive = false;
	bool restored_once = false;
	char hardware[192];
	char sock_path[PATH_MAX];
	int ipc_fd = -1;

	if (argc >= 2 && strcmp(argv[1], "--open") == 0)
		return run_client_open(argc, argv);

	action.sa_handler = stop_launcher;
	sigemptyset(&action.sa_mask);
	sigaction(SIGINT, &action, NULL);
	sigaction(SIGTERM, &action, NULL);
	sigaction(SIGHUP, &action, NULL);
	signal(SIGPIPE, SIG_IGN);

	if (pipe(sigchld_pipe) == 0) {
		for (int i = 0; i < 2; i++) {
			int fl = fcntl(sigchld_pipe[i], F_GETFL, 0);
			if (fl >= 0)
				fcntl(sigchld_pipe[i], F_SETFL, fl | O_NONBLOCK);
			fcntl(sigchld_pipe[i], F_SETFD, FD_CLOEXEC);
		}
	}
	action.sa_handler = handle_sigchld;
	action.sa_flags = SA_NOCLDSTOP;
	sigaction(SIGCHLD, &action, NULL);

	get_socket_path(sock_path, sizeof(sock_path));
	ipc_fd = setup_ipc_socket(sock_path);

	if (isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &original) == 0) {
		input_mode = original;
		input_mode.c_lflag &= ~(ICANON | ECHO);
		input_mode.c_cc[VMIN] = 1;
		input_mode.c_cc[VTIME] = 0;
		interactive = tcsetattr(STDIN_FILENO, TCSANOW, &input_mode) == 0;
	}

	deck.focused = true;
	deck.slots_dirty = true;
	deck.cards_dirty = true;

	get_hardware(hardware, sizeof(hardware));

	printf("\033[H\033[2J\033[?25l%s"
		"\033[1;36mCARD-DECK: LAUNCHER\033[0m\n\n"
		"\033[1;33mSystem\033[0m\n"
		"  Hardware : %s\n"
		"  Uptime   :\n  Load avg :\n  CPU      :\n  Memory   :\n  Time     :\n\n"
		"\033[1;32mCards\033[0m\n"
		"  F9 / F8       switch cards forward / backward\n"
		"  Alt+Tab       switch cards\n"
		"  Alt+Shift+Tab switch cards backward\n"
		"  Alt+Enter     open another terminal card\n"
		"  Alt+Q         close the focused card\n\n"
		"  \033[1;36m[ Open btop ]\033[0m  click or press b\n",
		interactive ? "\033[?1000h\033[?1006h\033[?1004h" : "", hardware);

	while (running) {
		if (deck.focused) {
			char uptime[64], load[128], cpu[32] = "--", memory[128] = "--", date[128];
			struct cpu_times current;
			struct memory_info memory_info;
			double percent;
			FILE *file = fopen("/proc/stat", "r");

			if (file) {
				bool valid = read_cpu_times(file, &current);
				fclose(file);
				if (valid) {
					if (have_previous && cpu_usage(&previous, &current, &percent))
						snprintf(cpu, sizeof(cpu), "%.1f%%", percent);
					previous = current;
					have_previous = true;
				}
			}
			file = fopen("/proc/meminfo", "r");
			if (file) {
				if (memory_usage(file, &memory_info))
					snprintf(memory, sizeof(memory),
							"%.1f%% used | %.1f / %.1f MiB free"
							" (%.1f MiB available)",
							memory_info.used_percent,
							(double)memory_info.free / 1024.0,
							(double)memory_info.total / 1024.0,
							(double)memory_info.available / 1024.0);
				fclose(file);
			}
			get_uptime(uptime, sizeof(uptime));
			get_load(load, sizeof(load));
			get_time(date, sizeof(date));
			printf("\033[5;14H%s\033[K\033[6;14H%s\033[K"
				"\033[7;14H%s\033[K\033[8;14H%s\033[K\033[9;14H%s\033[K",
				uptime, load, cpu, memory, date);
			if (fflush(stdout) != 0)
				break;
		}

		if (!restored_once) {
			restored_once = true;
			restore_persisted_deck(&deck);
			deck.slots_dirty = true;
			deck.cards_dirty = true;
		}
		if (deck.focused && (deck.slots_dirty || deck.cards_dirty))
			render_open_cards(&deck);

		wait_for_events(interactive, &parser, ipc_fd, &deck);
	}

	if (ipc_fd >= 0) {
		close(ipc_fd);
		unlink(sock_path);
	}
	if (sigchld_pipe[0] >= 0)
		close(sigchld_pipe[0]);
	if (sigchld_pipe[1] >= 0)
		close(sigchld_pipe[1]);
	if (interactive) {
		printf("\033[?1004l\033[?1000l\033[?1006l");
		tcsetattr(STDIN_FILENO, TCSANOW, &original);
	}
	printf("\033[?25h");
	fflush(stdout);
	return 0;
}
