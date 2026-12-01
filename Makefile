CC       ?= cc
PKG_CONFIG ?= pkg-config
PREFIX   ?= /usr/local
BINDIR   ?= $(PREFIX)/bin

CFLAGS   ?= -O2 -g
CFLAGS   += -Wall -Wextra -std=gnu99
CPPFLAGS += $(shell $(PKG_CONFIG) --cflags libmtp 2>/dev/null)
LDLIBS   += $(shell $(PKG_CONFIG) --libs libmtp 2>/dev/null || echo -lmtp)

BIN := kindle-mtp

all: $(BIN)

$(BIN): src/kindle_mtp.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $< $(LDFLAGS) $(LDLIBS)

install: $(BIN)
	install -d "$(DESTDIR)$(BINDIR)"
	install -m 0755 $(BIN) "$(DESTDIR)$(BINDIR)/$(BIN)"

uninstall:
	rm -f "$(DESTDIR)$(BINDIR)/$(BIN)"

clean:
	rm -f $(BIN) $(BIN).exe

.PHONY: all install uninstall clean
