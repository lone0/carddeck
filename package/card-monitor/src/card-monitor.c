#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define BTOP_BUTTON_ROW 18
#define BTOP_BUTTON_FIRST_COLUMN 3
#define BTOP_BUTTON_LAST_COLUMN 15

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

static volatile sig_atomic_t running = 1;

static void stop_monitor(int signal_number)
{
	(void)signal_number;
	running = 0;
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
		}
		else if (strcmp(key, "MemAvailable") == 0) {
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
				 strcmp(line, "Processor") == 0)) {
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

struct input_parser {
	unsigned int state;
	size_t length;
	char mouse[48];
};

static bool input_activates_btop(struct input_parser *parser, unsigned char c)
{
	switch (parser->state) {
	case 0:
		if (c == '\033')
			parser->state = 1;
		else if (c == 'b' || c == 'B')
			return true;
		break;
	case 1:
		parser->state = c == '[' ? 2 : 0;
		break;
	case 2:
		parser->state = c == '<' ? 3 : 0;
		parser->length = 0;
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
			return sscanf(parser->mouse, "%u;%u;%u%c%n",
					&button, &column, &row, &kind, &consumed) == 4 &&
				(size_t)consumed == parser->length &&
				button == 0 && kind == 'M' &&
				row == BTOP_BUTTON_ROW &&
				column >= BTOP_BUTTON_FIRST_COLUMN &&
				column <= BTOP_BUTTON_LAST_COLUMN;
		}
		if ((c < '0' || c > '9') && c != ';')
			parser->state = 0;
		break;
	}
	return false;
}

static void open_btop(void)
{
	pid_t child = fork();

	if (child == 0) {
		execlp("carddeck-btop", "carddeck-btop", (char *)NULL);
		_exit(127);
	}
}

static void wait_for_input(bool interactive, struct input_parser *parser)
{
	struct timespec start, now;

	if (clock_gettime(CLOCK_MONOTONIC, &start) != 0)
		return;

	while (running) {
		struct pollfd fd = {STDIN_FILENO, POLLIN, 0};
		int result;
		long elapsed;

		if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
			return;
		elapsed = (now.tv_sec - start.tv_sec) * 1000 +
			(now.tv_nsec - start.tv_nsec) / 1000000;
		if (elapsed >= 2000)
			return;

		result = poll(interactive ? &fd : NULL, interactive ? 1 : 0,
				(int)(2000 - elapsed));
		if (result < 0 && errno != EINTR)
			return;
		if (result > 0 && (fd.revents & POLLIN)) {
			unsigned char input[128];
			ssize_t count = read(STDIN_FILENO, input, sizeof(input));

			if (count <= 0)
				return;
			for (ssize_t i = 0; i < count; i++)
				if (input_activates_btop(parser, input[i]))
					open_btop();
		}
		if (result > 0 && (fd.revents & (POLLERR | POLLHUP | POLLNVAL)))
			return;
	}
}

int main(void)
{
	struct sigaction action = {0};
	struct cpu_times previous = {0};
	struct input_parser parser = {0};
	struct termios original, input_mode;
	bool have_previous = false;
	bool interactive = false;
	char hardware[192];

	action.sa_handler = stop_monitor;
	sigemptyset(&action.sa_mask);
	sigaction(SIGINT, &action, NULL);
	sigaction(SIGTERM, &action, NULL);
	sigaction(SIGHUP, &action, NULL);

	action.sa_handler = SIG_IGN;
	sigaction(SIGCHLD, &action, NULL);

	if (isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &original) == 0) {
		input_mode = original;
		input_mode.c_lflag &= ~(ICANON | ECHO);
		input_mode.c_cc[VMIN] = 1;
		input_mode.c_cc[VTIME] = 0;
		interactive = tcsetattr(STDIN_FILENO, TCSANOW, &input_mode) == 0;
	}

	get_hardware(hardware, sizeof(hardware));

	printf("\033[H\033[2J\033[?25l%s"
		"\033[1;36mCARD: MONITOR\033[0m\n\n"
		"\033[1;33mSystem\033[0m\n"
		"  Hardware : %s\n"
		"  Uptime   :\n  Load avg :\n  CPU      :\n  Memory   :\n  Time     :\n\n"
		"\033[1;32mCards\033[0m\n"
		"  F9 / F8       switch cards forward / backward\n"
		"  Alt+Tab       switch cards\n"
		"  Alt+Shift+Tab switch cards backward\n"
		"  Alt+Enter     open another terminal\n"
		"  Alt+Q         close the focused card\n\n"
		"  \033[1;36m[ Open btop ]\033[0m  click or press b\n",
		interactive ? "\033[?1000h\033[?1006h" : "", hardware);

	while (running) {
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

		wait_for_input(interactive, &parser);
	}
	if (interactive) {
		printf("\033[?1000l\033[?1006l");
		tcsetattr(STDIN_FILENO, TCSANOW, &original);
	}
	printf("\033[?25h");
	return 0;
}
