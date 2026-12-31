CFLAGS ?= -O2 -g
CFLAGS += -std=gnu11 -Wall -Wextra

pongmsgd: pongmsgd.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $<

clean:
	rm -f pongmsgd

.PHONY: clean
