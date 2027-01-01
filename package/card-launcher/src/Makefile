CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra
CFLAGS += -std=c11

.PHONY: all clean

all: card-launcher card-run carddeck-wifi

card-launcher: card-launcher.c wifi_ctl.c wifi_popup.c wifi_ctl.h wifi_popup.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ card-launcher.c wifi_ctl.c wifi_popup.c $(LDLIBS)

card-run: card-run.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $< $(LDLIBS)

carddeck-wifi: carddeck-wifi.c wifi_ctl.c wifi_ctl.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ carddeck-wifi.c wifi_ctl.c $(LDLIBS)

clean:
	rm -f card-launcher card-run carddeck-wifi
