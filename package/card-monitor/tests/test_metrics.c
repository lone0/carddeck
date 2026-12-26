#define main card_monitor_main
#include "../src/card-monitor.c"
#undef main

#include <assert.h>

static FILE *fixture(const char *text)
{
	FILE *file = tmpfile();
	assert(file);
	assert(fputs(text, file) >= 0);
	rewind(file);
	return file;
}

int main(void)
{
	struct cpu_times previous, current;
	struct memory_info memory;
	double percent;
	FILE *file = fixture("cpu 100 20 30 400 50 6 7 8 9 10\n");
	assert(read_cpu_times(file, &previous));
	fclose(file);
	assert(previous.total == 621 && previous.idle == 450);

	file = fixture("cpu 120 20 50 450 60 6 7 8 9 10\n");
	assert(read_cpu_times(file, &current));
	fclose(file);
	assert(cpu_usage(&previous, &current, &percent));
	assert(percent > 39.9 && percent < 40.1);
	assert(!cpu_usage(&current, &current, &percent));
	current.idle = previous.idle - 1;
	assert(!cpu_usage(&previous, &current, &percent));

	file = fixture("MemTotal: 1000 kB\nMemFree: 100 kB\nMemAvailable: 250 kB\n");
	assert(memory_usage(file, &memory));
	fclose(file);
	assert(memory.total == 1000 && memory.free == 100 && memory.available == 250);
	assert(memory.used_percent == 75.0);
	file = fixture("MemTotal: 1000 kB\nMemFree: 0 kB\nMemAvailable: 0 kB\n");
	assert(memory_usage(file, &memory));
	fclose(file);
	assert(memory.used_percent == 100.0);
	file = fixture("MemTotal: 1000 kB\nMemAvailable: 250 kB\n");
	assert(!memory_usage(file, &memory));
	fclose(file);
	file = fixture("MemTotal: 1000 kB\nMemFree: 1200 kB\nMemAvailable: 1500 kB\n");
	assert(memory_usage(file, &memory));
	fclose(file);
	assert(memory.free == 1000 && memory.available == 1000);
	assert(memory.used_percent == 0.0);
	return 0;
}
