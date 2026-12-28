CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra
CFLAGS += -std=c11

.PHONY: all clean

all: card-launcher card-run

card-launcher: card-launcher.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $< $(LDLIBS)

card-run: card-run.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $< $(LDLIBS)

clean:
	rm -f card-launcher card-run
