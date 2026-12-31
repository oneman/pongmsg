CFLAGS ?= -O2 -g
CFLAGS += -std=gnu11 -Wall -Wextra

all: pongmsgd pongmsg

%: %.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $<

clean:
	rm -f pongmsgd pongmsg

.PHONY: all clean
