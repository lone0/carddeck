CC ?= cc
CFLAGS ?= -O2

.PHONY: all clean

all: card-monitor

card-monitor: card-monitor.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $< $(LDLIBS)

clean:
	rm -f card-monitor
