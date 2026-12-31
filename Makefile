CFLAGS ?= -O2 -g
CFLAGS += -std=gnu11 -Wall -Wextra

PREFIX ?= /usr/local
LIBEXECDIR = $(PREFIX)/lib/techbryo

# gtk4-layer-shell has to come before gtk, which pulls in libwayland-client
GUI_PKGS = gtk4-layer-shell-0 gtk4 libpipewire-0.3

all: pongmsgd pongmsg techbryo techbryo-capture

pongmsgd pongmsg: %: %.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $<

techbryo: techbryo.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -DLIBEXECDIR='"$(LIBEXECDIR)"' \
	 $$(pkg-config --cflags $(GUI_PKGS)) $(LDFLAGS) -o $@ $< \
	 $$(pkg-config --libs $(GUI_PKGS)) -lm

techbryo-capture: techbryo.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -DTECHBRYO_CAPTURE $(LDFLAGS) -o $@ $<

# Lets techbryo listen when run from this directory, needed after each build
setcap: techbryo-capture
	sudo setcap cap_net_raw+ep techbryo-capture

# A package sets DESTDIR and runs setcap from its install script instead
install: techbryo techbryo-capture
	install -Dm755 techbryo $(DESTDIR)$(PREFIX)/bin/techbryo
	install -Dm755 techbryo-capture $(DESTDIR)$(LIBEXECDIR)/techbryo-capture
	install -Dm644 org.techbryo.desktop \
	 $(DESTDIR)$(PREFIX)/share/applications/org.techbryo.desktop
	install -Dm644 org.techbryo.svg \
	 $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/org.techbryo.svg
	[ -n "$(DESTDIR)" ] || setcap cap_net_raw+ep $(LIBEXECDIR)/techbryo-capture

# The Qt version, built with cmake in its own directory
qtechbryo:
	qtechbryo/bin/build

qtechbryo-test:
	qtechbryo/bin/test

# Repeat setcap after each install
qtechbryo-install: qtechbryo
	cmake --install qtechbryo/build --prefix $(HOME)/.local
	sudo setcap cap_net_raw+ep $(HOME)/.local/lib/qtechbryo/qtechbryo-capture

clean:
	rm -rf qtechbryo/build
	rm -f pongmsgd pongmsg techbryo techbryo-capture

.PHONY: all setcap install clean qtechbryo qtechbryo-test qtechbryo-install
