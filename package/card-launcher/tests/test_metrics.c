#define main card_launcher_main
#include "../src/card-launcher.c"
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
	char model[160] = "";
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

	file = fixture("processor : 0\nHardware : Board Model\n"
			"model name :  Example CPU  \n");
	assert(read_cpu_model(file, model, sizeof(model)));
	assert(strcmp(model, "Example CPU") == 0);
	fclose(file);
	file = fixture("processor : 0\nHardware : ARM Board\n");
	assert(read_cpu_model(file, model, sizeof(model)));
	assert(strcmp(model, "ARM Board") == 0);
	fclose(file);
	file = fixture("system type : lemote-yeeloong-2f-8.9inches\n"
			"cpu model : ICT Loongson-2 V0.3  FPU V0.1\n");
	assert(read_cpu_model(file, model, sizeof(model)));
	assert(strcmp(model, "lemote-yeeloong-2f-8.9inches") == 0);
	fclose(file);
	file = fixture("processor : 0\ncpu model : ICT Loongson-2 V0.3\n");
	assert(read_cpu_model(file, model, sizeof(model)));
	assert(strcmp(model, "ICT Loongson-2 V0.3") == 0);
	fclose(file);
	file = fixture("processor : 0\nmodel name :  \n");
	assert(!read_cpu_model(file, model, sizeof(model)));
	fclose(file);
	return 0;
}
