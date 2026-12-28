#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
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

static bool write_file_atomic(const char *path, const char *data, size_t len)
{
	char tmp[PATH_MAX];
	int fd;
	size_t written = 0;

	if (snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid()) >=
			(int)sizeof(tmp))
		return false;
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return false;
	while (written < len) {
		ssize_t n = write(fd, data + written, len - written);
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
