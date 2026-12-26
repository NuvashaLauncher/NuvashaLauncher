# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only
#
# Hand-written Makefile for nuvashalauncher.
# Release objects live in build/, sanitizer objects in build-debug/.

CC         ?= gcc
AR         ?= ar
PKG_CONFIG ?= pkg-config
PREFIX     ?= /usr/local
VERSION    := $(strip $(shell cat VERSION))
FLATPAK    ?= 0

# Layer-isolated pkg-config dependencies:
# - src/core/ and src/cli/ compile ONLY against CORE_PKGS (no GTK/Adwaita/epoxy).
# - src/ui/ and src/main.c compile against CORE_PKGS + UI_PKGS.
CORE_PKGS := gio-2.0 gio-unix-2.0 json-glib-1.0 libsoup-3.0 libarchive libsecret-1
UI_PKGS   := gtk4 "libadwaita-1 >= 1.8" epoxy md4c-html libxml-2.0
PKGS      := $(UI_PKGS) $(CORE_PKGS)

# Goals that do not need the launcher's GTK development packages.
NO_LAUNCHER_GOALS := test-flatpak-runtime test-list check-potfiles check-translations pot po-update uninstall clean help metadata \
                     website website-serve build/nuvasha-website build/nuvasha-website-server
ifneq ($(filter-out $(NO_LAUNCHER_GOALS),$(MAKECMDGOALS)),)
NEEDS_BUILD := 1
else ifeq ($(MAKECMDGOALS),)
NEEDS_BUILD := 1
endif

ifeq ($(NEEDS_BUILD),1)
CORE_PKG_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(CORE_PKGS) | \
	sed -e 's/ -I/ -isystem /g' -e 's/^-I/-isystem /')
CORE_PKG_LIBS := $(shell $(PKG_CONFIG) --libs $(CORE_PKGS)) -lm
PKG_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(PKGS) | \
	sed -e 's/ -I/ -isystem /g' -e 's/^-I/-isystem /')
PKG_LIBS := $(shell $(PKG_CONFIG) --libs $(PKGS)) -lm
ifeq ($(strip $(PKG_CFLAGS)),)
$(error pkg-config could not find the required development packages: $(PKGS))
endif
else
CORE_PKG_CFLAGS :=
CORE_PKG_LIBS   :=
PKG_CFLAGS :=
PKG_LIBS   :=
endif

override CPPFLAGS += -DNUVASHALAUNCHER_LOCALE_DIR=\"$(PREFIX)/share/locale\"
override CPPFLAGS += -DNUVASHALAUNCHER_VERSION=\"$(VERSION)\"
override CPPFLAGS += -DNUVASHALAUNCHER_DATA_DIR=\"$(PREFIX)/share/nuvashalauncher\"
DEV_CPPFLAGS := -DNUVASHALAUNCHER_SOURCE_DATA_DIR=\"$(CURDIR)/data\" \
                -DNUVASHALAUNCHER_SOURCE_RESOURCE_DIR=\"$(CURDIR)/resources\" \
                -DNUVASHALAUNCHER_BUILD_SCHEMA_DIR=\"$(CURDIR)/build/schemas\"
ifeq ($(FLATPAK),1)
override CPPFLAGS += -DNUVASHALAUNCHER_FLATPAK
endif
ifneq ($(strip $(CURSEFORGE_API_KEY)),)
override CPPFLAGS += -DNUVASHALAUNCHER_CURSEFORGE_API_KEY=\"$(CURSEFORGE_API_KEY)\"
endif

LOCALES := $(filter-out \#%,$(shell cat po/LINGUAS))
LOCALE_MOS := $(LOCALES:%=build/locale/%/LC_MESSAGES/nuvashalauncher.mo)
SCHEMA_XML := data/schemas/io.github.nuvashalauncher.nuvashalauncher.gschema.xml
SCHEMA_COMPILED := build/schemas/gschemas.compiled
DESKTOP_IN := data/desktop/io.github.nuvashalauncher.nuvashalauncher.desktop.in
DESKTOP_OUT := build/io.github.nuvashalauncher.nuvashalauncher.desktop
METAINFO_IN := data/desktop/io.github.nuvashalauncher.nuvashalauncher.metainfo.xml.in
METAINFO_OUT := build/io.github.nuvashalauncher.nuvashalauncher.metainfo.xml
DBUS_SERVICE_IN := data/desktop/io.github.nuvashalauncher.nuvashalauncher.service.in
DBUS_SERVICE_OUT := build/io.github.nuvashalauncher.nuvashalauncher.service

WARN_FLAGS := -Wshadow -Wformat=2 -Wstrict-prototypes -Wmissing-prototypes -Wundef -Wnull-dereference -Wimplicit-fallthrough
CFLAGS     ?= -Wall -Wextra -Wpedantic -pipe
override CFLAGS += -std=c17 $(WARN_FLAGS) -Wno-overlength-strings -MMD -MP
FORTIFY_FLAG := $(if $(findstring _FORTIFY_SOURCE,$(CFLAGS) $(CPPFLAGS)),,-D_FORTIFY_SOURCE=2)
RELFLAGS   := -O2 -flto=auto $(FORTIFY_FLAG) -fstack-protector-strong -ffunction-sections -fdata-sections -fPIC
RELLDFLAGS := -pie -flto=auto -Wl,-z,relro,-z,now -Wl,--gc-sections -Wl,--as-needed -Wl,-Bsymbolic-functions
DBGFLAGS   := -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all

BIN    := build/nuvashalauncher
DBGBIN := build-debug/nuvashalauncher

# Object and dependency paths follow the source tree.
# Include directories are scoped to layer roots so headers are path-qualified
# (e.g. #include "util/fs.h") and core/ and cli/ cannot include UI headers.
CORE_INCLUDES := -Isrc/core
CLI_INCLUDES  := -Isrc/core -Isrc/cli
SRC_DIRS      := $(shell find src -type d | sort)
SRC_INCLUDES  := -Isrc -Isrc/core -Isrc/cli -Isrc/ui
SRCS          := $(foreach d,$(SRC_DIRS),$(wildcard $(d)/*.c))

RELOBJS := $(patsubst %.c,build/%.o,$(SRCS))
DBGOBJS := $(patsubst %.c,build-debug/%.o,$(SRCS))
RESOURCE_C := build/nuvashalauncher-resources.c
RESOURCE_O := build/nuvashalauncher-resources.o
RESOURCE_DBG_O := build-debug/nuvashalauncher-resources.o
RELOBJS += $(RESOURCE_O)
DBGOBJS += $(RESOURCE_DBG_O)
RELDEPS := $(RELOBJS:.o=.d)
DBGDEPS := $(DBGOBJS:.o=.d)

.PHONY: all debug test test-list test-display test-flatpak-runtime test-debug test-lsan \
        static-analysis pot po-update check-potfiles check-translations website website-serve \
        screenshots showcase website-media clean install uninstall help metadata force-build-config

all: $(if $(SRCS),$(BIN)) $(LOCALE_MOS) $(SCHEMA_COMPILED) $(DESKTOP_OUT) $(METAINFO_OUT) $(DBUS_SERVICE_OUT)

metadata: $(DESKTOP_OUT) $(METAINFO_OUT)

debug: $(if $(SRCS),$(DBGBIN)) $(SCHEMA_COMPILED)

$(BIN): $(RELOBJS) | build
	$(CC) $(RELFLAGS) $(LDFLAGS) $(RELLDFLAGS) -o $@ $(RELOBJS) $(PKG_LIBS)

$(DBGBIN): $(DBGOBJS) | build-debug
	$(CC) $(DBGFLAGS) $(LDFLAGS) -o $@ $(DBGOBJS) $(PKG_LIBS)

# Per-layer release compilation rules (compile-time core/cli isolation + G_LOG_DOMAIN).
build/src/core/%.o: src/core/%.c | build
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CORE_INCLUDES) -DG_LOG_DOMAIN=\"nuvashalauncher-core\" $(CFLAGS) $(RELFLAGS) $(CORE_PKG_CFLAGS) -c -o $@ $<

build/src/cli/%.o: src/cli/%.c | build
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CLI_INCLUDES) -DG_LOG_DOMAIN=\"nuvashalauncher-cli\" $(CFLAGS) $(RELFLAGS) $(CORE_PKG_CFLAGS) -c -o $@ $<

build/%.o: %.c | build
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(SRC_INCLUDES) -DG_LOG_DOMAIN=\"nuvashalauncher-ui\" $(CFLAGS) $(RELFLAGS) $(PKG_CFLAGS) -c -o $@ $<

# Per-layer sanitizer compilation rules.
build-debug/src/core/%.o: src/core/%.c | build-debug
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(DEV_CPPFLAGS) $(CORE_INCLUDES) -DG_LOG_DOMAIN=\"nuvashalauncher-core\" $(CFLAGS) $(DBGFLAGS) $(CORE_PKG_CFLAGS) -c -o $@ $<

build-debug/src/cli/%.o: src/cli/%.c | build-debug
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(DEV_CPPFLAGS) $(CLI_INCLUDES) -DG_LOG_DOMAIN=\"nuvashalauncher-cli\" $(CFLAGS) $(DBGFLAGS) $(CORE_PKG_CFLAGS) -c -o $@ $<

build-debug/%.o: %.c | build-debug
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(DEV_CPPFLAGS) $(SRC_INCLUDES) -DG_LOG_DOMAIN=\"nuvashalauncher-ui\" $(CFLAGS) $(DBGFLAGS) $(PKG_CFLAGS) -c -o $@ $<

ifeq ($(NEEDS_BUILD),1)
RESOURCE_DEPS := $(shell glib-compile-resources --generate-dependencies --sourcedir=resources --sourcedir=data resources/nuvashalauncher.gresource.xml)
endif
$(RESOURCE_C): resources/nuvashalauncher.gresource.xml $(RESOURCE_DEPS) | build
	glib-compile-resources --generate-source --target=$@ --sourcedir=resources --sourcedir=data $<

$(RESOURCE_O): $(RESOURCE_C) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(RELFLAGS) $(PKG_CFLAGS) -Wno-overlength-strings -c -o $@ $<

$(RESOURCE_DBG_O): $(RESOURCE_C) | build-debug
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DBGFLAGS) $(PKG_CFLAGS) -Wno-overlength-strings -c -o $@ $(RESOURCE_C)

include mk/i18n.mk
include mk/install.mk
include mk/website.mk
include mk/tests.mk
build/nuvasha-capture-media: $(TESTLIBSO)

# Read the last recorded configuration without writing during make -n or -q.
# A changed configuration updates a normal prerequisite, including when switching back.
shell_quote = '$(subst ','"'"',$(1))'
config_hash = $(word 1,$(shell printf '%s\n' $(foreach var,$(1),$(call shell_quote,$($(var)))) | sha256sum))
launcher_config_vars := CC AR CORE_PKG_CFLAGS CORE_PKG_LIBS PKG_CFLAGS PKG_LIBS CPPFLAGS CFLAGS LDFLAGS
release_config := $(call config_hash,$(launcher_config_vars) RELFLAGS RELLDFLAGS)
debug_config := $(call config_hash,$(launcher_config_vars) DBGFLAGS)
prefix_config := $(call config_hash,PREFIX)
website_config := $(call config_hash,CC PKG_CONFIG WEBSITE_CFLAGS LDFLAGS)

define track_build_config
$(1): $(if $(filter $(2),$(shell cat $(1) 2>/dev/null)),,force-build-config) | $(patsubst %/,%,$(dir $(1)))
	@tmp=$$$$(mktemp "$$@.XXXXXX") && printf '%s\n' '$(2)' > "$$$$tmp" && mv -f "$$$$tmp" "$$@"
endef

$(eval $(call track_build_config,build/.prefix-config,$(prefix_config)))
$(eval $(call track_build_config,build/.website-config,$(website_config)))
$(DBUS_SERVICE_OUT): build/.prefix-config
build/nuvasha-website build/nuvasha-website-server: build/.website-config

ifeq ($(NEEDS_BUILD),1)
$(eval $(call track_build_config,build/.release-config,$(release_config)))
$(eval $(call track_build_config,build-debug/.debug-config,$(debug_config)))
$(RELOBJS) build/test-secret-store.o $(ANALYZER_STAMPS) $(TESTRUNNER): build/.release-config
$(DBGOBJS) build-debug/test-secret-store.o: build-debug/.debug-config
endif

help:
	@echo "Nuvasha Launcher build targets:"
	@echo "  make [all]                    Build the release, locales, schemas, and desktop metadata"
	@echo "  make debug                    Build the launcher with ASan and UBSan"
	@echo "  make metadata                 Generate the desktop entry and AppStream metadata"
	@echo "  make install                  Install files (supports PREFIX and DESTDIR)"
	@echo "  make uninstall                Remove installed files (supports PREFIX and DESTDIR)"
	@echo "  make test [FLAGS]             Run unit/integration tests (compact & live-streamed)"
	@echo "  make test-debug [FLAGS]       Run tests with ASan + UBSan + LSan"
	@echo "  make test-list [TESTS=...]    List available test binaries"
	@echo "  make test-display             Run tests requiring a private headless display backend"
	@echo "  make test-flatpak-runtime     Run smoke tests for the installed Flatpak"
	@echo "  make test-lsan                 Run sanitizer tests with leak detection"
	@echo "  make static-analysis          Run GCC -fanalyzer across every source file"
	@echo "  make check-potfiles           Verify po/POTFILES.in matches translatable files"
	@echo "  make check-translations       Verify the source inventory and validate PO catalogs"
	@echo "  make po-update                Refresh po/*.po catalogs from current sources"
	@echo "  make pot                      Generate the gettext template"
	@echo "  make website                  Build the website into website/build/"
	@echo "  make website-serve            Build the website and serve it on http://localhost:8000"
	@echo "  make screenshots              Capture the desktop screenshots"
	@echo "  make showcase                 Capture the showcase media"
	@echo "  make website-media            Capture all website media"
	@echo "  make clean                    Remove build artifacts"
	@echo ""
	@echo "Test flags:"
	@echo "  TESTS=\"unit cli\"              Filter test binaries by substring"
	@echo "  CASE=/unit/json/int-range     Filter GTest subtests (-p pattern)"
	@echo "  V=1                           Show raw test output"
	@echo "  FAIL_FAST=1                   Stop launching tests after the first failure"
	@echo "  KEEP_TMP=1                    Preserve isolated test temp directories"
	@echo "  TIMEOUT=10                    Kill any test binary running longer than N seconds"
	@echo "  REPEAT=5                      Repeat selected tests N times"
	@echo "  REQUIRE_DISPLAY=1             Require a private headless display backend (exit 77 if unavailable)"

clean:
	rm -rf build/src build-debug/src build/.analyzer build/tests build-debug/tests \
		build/test-tmp-* build/locale build/schemas website/build
	rm -f $(BIN) $(DBGBIN) $(RESOURCE_C) $(RESOURCE_O) $(RESOURCE_DBG_O) \
		$(RESOURCE_O:.o=.d) $(RESOURCE_DBG_O:.o=.d) \
		$(CORELIB) $(CORELIBDBG) $(TESTBIN) $(TESTDBGBIN) $(TESTLIBSO) $(TESTLIBDBGA) $(TESTRUNNER) \
		build/test-secret-store.o build/test-secret-store.d \
		build-debug/test-secret-store.o build-debug/test-secret-store.d \
		$(DESKTOP_OUT) $(METAINFO_OUT) $(METAINFO_OUT).tmp $(DBUS_SERVICE_OUT) $(POT_FILE) \
		build/nuvasha-website build/nuvasha-website-server build/nuvasha-capture-media \
		build/.release-config build-debug/.debug-config build/.prefix-config build/.website-config

build build-debug build/tests build-debug/tests:
	mkdir -p $@

$(SCHEMA_COMPILED): $(SCHEMA_XML) | build/schemas
	glib-compile-schemas --targetdir=build/schemas $(dir $(SCHEMA_XML))

$(DESKTOP_OUT): $(DESKTOP_IN) po/LINGUAS $(wildcard po/*.po) | build
	msgfmt --desktop --template=$< -d po -o $@

$(METAINFO_OUT): $(METAINFO_IN) VERSION po/LINGUAS $(wildcard po/*.po) | build
	msgfmt --xml --template=$< -d po -o $@.tmp
	sed -i 's|version="@VERSION@"|version="$(VERSION)"|' $@.tmp
	mv $@.tmp $@

$(DBUS_SERVICE_OUT): $(DBUS_SERVICE_IN) Makefile | build
	sed 's|@BINDIR@|$(PREFIX)/bin|g' $< > $@

build/schemas:
	mkdir -p $@

ifeq ($(NEEDS_BUILD),1)
-include $(RELDEPS) $(DBGDEPS) $(TESTDEPS) $(TESTDBGDEPS) build/test-secret-store.d build-debug/test-secret-store.d $(ANALYZER_DEPS)
endif
