#define _POSIX_C_SOURCE 200809L

#include <inttypes.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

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

int main(void)
{
	struct sigaction action = {0};
	struct cpu_times previous = {0};
	bool have_previous = false;
	char hostname[256] = "unknown";

	action.sa_handler = stop_monitor;
	sigemptyset(&action.sa_mask);
	sigaction(SIGINT, &action, NULL);
	sigaction(SIGTERM, &action, NULL);
	sigaction(SIGHUP, &action, NULL);

	if (gethostname(hostname, sizeof(hostname) - 1) != 0)
		snprintf(hostname, sizeof(hostname), "unknown");
	hostname[sizeof(hostname) - 1] = '\0';

	printf("\033[H\033[2J\033[?25l"
		"\033[1;36mCARD: MONITOR\033[0m\n\n"
		"This is a fullscreen terminal card managed by Sway.\n\n"
		"\033[1;33mSystem\033[0m\n"
		"  Hostname : %s\n"
		"  Uptime   :\n  Load avg :\n  CPU      :\n  Memory   :\n  Time     :\n\n"
		"\033[1;32mCards\033[0m\n"
		"  F9 / F8       switch cards forward / backward\n"
		"  Alt+Tab       switch cards\n"
		"  Alt+Shift+Tab switch cards backward\n"
		"  Alt+Enter     open another terminal\n"
		"  Alt+Q         close the focused card\n", hostname);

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
		printf("\033[7;14H%s\033[K\033[8;14H%s\033[K"
			"\033[9;14H%s\033[K\033[10;14H%s\033[K\033[11;14H%s\033[K",
			uptime, load, cpu, memory, date);
		if (fflush(stdout) != 0)
			break;

		struct timespec delay = {2, 0};
		while (running && nanosleep(&delay, &delay) != 0)
			;
	}
	printf("\033[?25h");
	return 0;
}
