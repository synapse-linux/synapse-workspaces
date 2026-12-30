# SPDX-License-Identifier: MIT
CC ?= cc
PKG_CONFIG ?= pkg-config
PREFIX ?= /usr
BINDIR ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share
INCLUDEDIR ?= $(PREFIX)/include
BUILD_DIR ?= build
CORE_ROOT ?=

BASE_CPPFLAGS = -D_FORTIFY_SOURCE=3
BASE_CFLAGS = -O2 -g -std=c17 -Wall -Wextra -Wpedantic -Werror -fstack-protector-strong -fPIE -march=x86-64 -mtune=generic
BASE_LDFLAGS = -Wl,-z,relro,-z,now -pie

ifeq ($(strip $(CORE_ROOT)),)
CORE_CFLAGS = $(shell $(PKG_CONFIG) --cflags synapse-core)
CORE_LIBS = $(shell $(PKG_CONFIG) --libs synapse-core)
else
CORE_CFLAGS = -I$(CORE_ROOT)$(PREFIX)/include
CORE_LIBS = -L$(CORE_ROOT)$(PREFIX)/lib -lsynapse-core
endif

CPPFLAGS ?=
CFLAGS ?=
LDFLAGS ?=
LDLIBS ?=

TARGET = $(BUILD_DIR)/synapse-workspaces
SOURCES = src/main.c src/state.c src/backend.c src/reconcile.c src/watch.c
OBJECTS = $(SOURCES:src/%.c=$(BUILD_DIR)/%.o)

.PHONY: all clean test install
all: $(TARGET)

$(BUILD_DIR):
	install -d -m 0755 "$@"

$(BUILD_DIR)/%.o: src/%.c src/workspaces_internal.h include/synapse/workspaces.h | $(BUILD_DIR)
	$(CC) $(BASE_CPPFLAGS) $(CPPFLAGS) $(BASE_CFLAGS) $(CFLAGS) -Iinclude $(CORE_CFLAGS) \
		$(shell $(PKG_CONFIG) --cflags json-c) -c -o "$@" "$<"

$(TARGET): $(OBJECTS)
	$(CC) -o "$@" $(OBJECTS) $(BASE_LDFLAGS) $(LDFLAGS) $(CORE_LIBS) \
		$(shell $(PKG_CONFIG) --libs json-c) $(LDLIBS)

test: $(TARGET)
	python3 -B tests/test_distribution.py
	LD_LIBRARY_PATH="$(CORE_ROOT)$(PREFIX)/lib$${LD_LIBRARY_PATH:+:$${LD_LIBRARY_PATH}}" \
		./tests/run.sh "$(abspath $(TARGET))"

install: $(TARGET)
	install -D -m 0755 "$(TARGET)" "$(DESTDIR)$(BINDIR)/synapse-workspaces"
	install -D -m 0644 include/synapse/workspaces.h "$(DESTDIR)$(INCLUDEDIR)/synapse/workspaces.h"
	install -D -m 0644 data/45-synapse-workspaces.conf "$(DESTDIR)$(DATADIR)/synapse-workspaces/45-synapse-workspaces.conf"
	install -D -m 0644 README.md "$(DESTDIR)$(DATADIR)/doc/synapse-workspaces/README.md"
	install -D -m 0644 CHANGELOG.md "$(DESTDIR)$(DATADIR)/doc/synapse-workspaces/CHANGELOG.md"
	install -D -m 0644 docs/json-contracts.md "$(DESTDIR)$(DATADIR)/doc/synapse-workspaces/json-contracts.md"
	install -D -m 0644 LICENSE "$(DESTDIR)$(DATADIR)/licenses/synapse-workspaces/LICENSE"
	install -D -m 0644 docs/LICENSE-AUTHORITY.md "$(DESTDIR)$(DATADIR)/doc/synapse-workspaces/LICENSE-AUTHORITY.md"

clean:
	rm -rf "$(BUILD_DIR)"
