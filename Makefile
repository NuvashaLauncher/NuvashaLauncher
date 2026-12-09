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

# Libraries Nuvasha Launcher links against. GTK loads the available display backend at
# runtime, so Nuvasha Launcher does not link to a window-system backend directly.
# gio-unix-2.0 is the Linux part of GIO itself (no display involved) and
# provides the output stream that writes a download into its temporary
# file descriptor.
PKGS := gtk4 libadwaita-1 json-glib-1.0 libsoup-3.0 libarchive gio-unix-2.0 epoxy libsecret-1

# Goals that do not need the launcher's GTK development packages.
NO_LAUNCHER_GOALS := test-flatpak-runtime test-list check-potfiles pot po-update uninstall clean help metadata \
                     website website-serve build/nuvasha-website build/nuvasha-website-server
ifneq ($(filter-out $(NO_LAUNCHER_GOALS),$(MAKECMDGOALS)),)
NEEDS_BUILD := 1
else ifeq ($(MAKECMDGOALS),)
# No goal named: the default goal builds the launcher.
NEEDS_BUILD := 1
endif

ifeq ($(NEEDS_BUILD),1)
# pkg-config prints -I paths; use -isystem so warnings are only about our
# own code and not about the GTK/GLib headers themselves.
PKG_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(PKGS) | \
	sed -e 's/ -I/ -isystem /g' -e 's/^-I/-isystem /')
PKG_LIBS := $(shell $(PKG_CONFIG) --libs $(PKGS)) -lm
ifeq ($(strip $(PKG_CFLAGS)),)
$(error pkg-config could not find the required development packages: $(PKGS))
endif
else
# These goals do not need the launcher libraries.
PKG_CFLAGS :=
PKG_LIBS    :=
endif
CPPFLAGS += -DNUVASHALAUNCHER_LOCALE_DIR=\"$(PREFIX)/share/locale\"
CPPFLAGS += -DNUVASHALAUNCHER_VERSION=\"$(VERSION)\"
CPPFLAGS += -DNUVASHALAUNCHER_DATA_DIR=\"$(PREFIX)/share/nuvashalauncher\"
CPPFLAGS += -DNUVASHALAUNCHER_SOURCE_DATA_DIR=\"$(CURDIR)/data\"
CPPFLAGS += -DNUVASHALAUNCHER_SOURCE_RESOURCE_DIR=\"$(CURDIR)/resources\"
CPPFLAGS += -DNUVASHALAUNCHER_BUILD_SCHEMA_DIR=\"$(CURDIR)/build/schemas\"
ifeq ($(FLATPAK),1)
CPPFLAGS += -DNUVASHALAUNCHER_FLATPAK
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

CFLAGS     ?= -std=c17 -Wall -Wextra -Wpedantic -Wno-overlength-strings -MMD -MP -pipe
override CFLAGS += -Wno-overlength-strings
FORTIFY_FLAG := $(if $(findstring _FORTIFY_SOURCE,$(CFLAGS) $(CPPFLAGS)),,-D_FORTIFY_SOURCE=2)
RELFLAGS   := -O2 -flto=auto $(FORTIFY_FLAG) -fstack-protector-strong -ffunction-sections -fdata-sections -fPIC
RELLDFLAGS := -pie -flto=auto -Wl,-z,relro,-z,now -Wl,--gc-sections -Wl,--as-needed -Wl,-Bsymbolic-functions
DBGFLAGS   := -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all

BIN    := build/nuvashalauncher
DBGBIN := build-debug/nuvashalauncher

# Object and dependency paths follow the source tree. Headers are included
# by bare name via the -I flags.
SRC_DIRS := $(shell find src -type d | sort)
SRC_INCLUDES := $(patsubst %,-I%,$(SRC_DIRS))
SRCS    := $(foreach d,$(SRC_DIRS),$(wildcard $(d)/*.c))
CPPFLAGS += $(SRC_INCLUDES)
RELOBJS := $(patsubst %.c,build/%.o,$(SRCS))
DBGOBJS := $(patsubst %.c,build-debug/%.o,$(SRCS))
RESOURCE_C := build/nuvashalauncher-resources.c
RESOURCE_O := build/nuvashalauncher-resources.o
RESOURCE_DBG_O := build-debug/nuvashalauncher-resources.o
RELOBJS += $(RESOURCE_O)
DBGOBJS += $(RESOURCE_DBG_O)
RELDEPS := $(RELOBJS:.o=.d)
DBGDEPS := $(DBGOBJS:.o=.d)

# Tests link the src files they need; src/main.c is excluded because it
# owns main().
TESTLIBSRCS := $(filter-out src/main.c,$(SRCS))
SECRET_STORE_OBJ := src/core/accounts/secret-store.o
TESTLIBOBJS := $(filter-out build/$(SECRET_STORE_OBJ),$(patsubst %.c,build/%.o,$(TESTLIBSRCS))) build/test-secret-store.o
TESTLIBDBGOBJS := $(filter-out build-debug/$(SECRET_STORE_OBJ),$(patsubst %.c,build-debug/%.o,$(TESTLIBSRCS))) build-debug/test-secret-store.o
TESTBIN     := build/nuvashalauncher-test
TESTDBGBIN  := build-debug/nuvashalauncher-test
TESTLIBSO   := build/libnuvashalauncher.so
TESTLIBDBGA := build-debug/libnuvashalauncher.a
TESTSRCS    := $(shell find tests -path tests/fixtures -prune -o -type f -name 'test-*.c' -print)
TESTNAMES   := $(basename $(sort $(notdir $(TESTSRCS))))
ifneq ($(words $(TESTSRCS)),$(words $(TESTNAMES)))
$(error Test source basenames must be unique under tests/)
endif
$(foreach source,$(TESTSRCS),$(eval test_source_$(basename $(notdir $(source))) := $(source)))
TESTBINS    := $(addprefix build/tests/,$(TESTNAMES))
TESTDBGBINS := $(addprefix build-debug/tests/,$(TESTNAMES))
# Include the source path in dependency filenames so moving a test retires its old dependencies.
test_dep_suffix = .$(subst /,-,$(test_source_$(1))).deps.d
TESTDEPS    := $(foreach bin,$(TESTBINS),$(bin)$(call test_dep_suffix,$(notdir $(bin))))
TESTDBGDEPS := $(foreach bin,$(TESTDBGBINS),$(bin)$(call test_dep_suffix,$(notdir $(bin))))

TESTS ?=
CASE ?=
V ?= 0
FAIL_FAST ?= 0
KEEP_TMP ?= 0
TIMEOUT ?= 0
REPEAT ?= 1
REQUIRE_DISPLAY ?= 0
ifneq ($(strip $(TESTS)),)
SELECTED_TESTBINS := $(sort $(foreach t,$(TESTS),$(foreach b,$(TESTBINS),$(if $(findstring $(t),$(b)),$(b),))))
SELECTED_TESTDBGBINS := $(sort $(foreach t,$(TESTS),$(foreach b,$(TESTDBGBINS),$(if $(findstring $(t),$(b)),$(b),))))
ifeq ($(strip $(SELECTED_TESTBINS)),)
$(error No tests matched TESTS="$(TESTS)". Run 'make test-list' to see available tests)
endif
else
SELECTED_TESTBINS := $(TESTBINS)
SELECTED_TESTDBGBINS := $(TESTDBGBINS)
endif
RUNNER_FLAGS := $(if $(filter 1,$(V)),--verbose,) \
	$(if $(filter 1,$(FAIL_FAST)),--fail-fast,) \
	$(if $(filter 1,$(KEEP_TMP)),--keep-tmp,) \
	$(if $(filter-out 0,$(TIMEOUT)),--timeout $(TIMEOUT),) \
	$(if $(filter-out 1,$(REPEAT)),--repeat $(REPEAT),) \
	$(if $(filter 1,$(REQUIRE_DISPLAY)),--require-display,) \
	$(if $(strip $(CASE)),--case "$(CASE)",)

.PHONY: all debug test test-list test-display test-flatpak-runtime test-debug test-lsan static-analysis pot po-update check-potfiles website website-serve clean install uninstall help metadata

all: $(if $(SRCS),$(BIN)) $(LOCALE_MOS) $(SCHEMA_COMPILED) $(DESKTOP_OUT) $(METAINFO_OUT) $(DBUS_SERVICE_OUT)

metadata: $(DESKTOP_OUT) $(METAINFO_OUT)

debug: $(if $(SRCS),$(DBGBIN))

$(BIN): $(RELOBJS) | build
	$(CC) $(RELFLAGS) $(RELLDFLAGS) -o $@ $(RELOBJS) $(PKG_LIBS)

$(TESTBIN): $(filter-out build/$(SECRET_STORE_OBJ),$(RELOBJS)) build/test-secret-store.o | build
	$(CC) $(RELFLAGS) $(RELLDFLAGS) -o $@ $^ $(PKG_LIBS)

$(TESTDBGBIN): $(filter-out build-debug/$(SECRET_STORE_OBJ),$(DBGOBJS)) build-debug/test-secret-store.o | build-debug
	$(CC) $(DBGFLAGS) -o $@ $^ $(PKG_LIBS)

build/test-secret-store.o: src/core/accounts/secret-store.c | build
	$(CC) $(CPPFLAGS) -DNUVASHALAUNCHER_TEST_BUILD $(CFLAGS) $(RELFLAGS) $(PKG_CFLAGS) -c -o $@ $<

build-debug/test-secret-store.o: src/core/accounts/secret-store.c | build-debug
	$(CC) $(CPPFLAGS) -DNUVASHALAUNCHER_TEST_BUILD $(CFLAGS) $(DBGFLAGS) $(PKG_CFLAGS) -c -o $@ $<

$(DBGBIN): $(DBGOBJS) | build-debug
	$(CC) $(DBGFLAGS) -o $@ $(DBGOBJS) $(PKG_LIBS)

build/%.o: %.c | build
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(RELFLAGS) $(PKG_CFLAGS) -c -o $@ $<

$(RESOURCE_C): resources/nuvashalauncher.gresource.xml resources/nuvashalauncher.css resources/fallback.png $(wildcard resources/ui/*.ui) $(wildcard data/icons/scalable/actions/*.svg) | build
	glib-compile-resources --generate-source --target=$@ --sourcedir=resources --sourcedir=data $<

$(RESOURCE_O): $(RESOURCE_C) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(RELFLAGS) $(PKG_CFLAGS) -Wno-overlength-strings -c -o $@ $<

build-debug/%.o: %.c | build-debug
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DBGFLAGS) $(PKG_CFLAGS) -c -o $@ $<

$(RESOURCE_DBG_O): $(RESOURCE_C) | build-debug
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DBGFLAGS) $(PKG_CFLAGS) -Wno-overlength-strings -c -o $@ $(RESOURCE_C)

$(TESTLIBSO): $(TESTLIBOBJS) $(RESOURCE_O) | build
	$(CC) $(RELFLAGS) -shared -o $@ $(TESTLIBOBJS) $(RESOURCE_O) $(PKG_LIBS)

TEST_CPPFLAGS_BASE := -Itests/support -Itests/core/minecraft -Itests/core/modpack \
	-DNUVASHALAUNCHER_DATA_DIR=\"$(CURDIR)/data\" \
	-DNUVASHALAUNCHER_BUILD_DIR=\"$(CURDIR)/build\" \
	-DNUVASHALAUNCHER_BUILD_SCHEMA_DIR=\"$(CURDIR)/build/schemas\" \
	-DNUVASHALAUNCHER_TEST_FIXTURES=\"$(CURDIR)/tests/fixtures\" \
	-DNUVASHALAUNCHER_SRC_DIR=\"$(CURDIR)/src\" \
	-DNUVASHALAUNCHER_PO_DIR=\"$(CURDIR)/po\"
TEST_CPPFLAGS := $(TEST_CPPFLAGS_BASE) -DNUVASHALAUNCHER_BIN=\"$(CURDIR)/$(TESTBIN)\"
TEST_DBG_CPPFLAGS := $(TEST_CPPFLAGS_BASE) -DNUVASHALAUNCHER_BIN=\"$(CURDIR)/$(TESTDBGBIN)\"

# Resolve each flat output name to its source after the test stem is known.
# The release test library remains order-only to avoid relinking all test
# binaries when only the shared library changes.
.SECONDEXPANSION:
$(TESTBINS): build/tests/%: $$(test_source_$$*) Makefile | build/tests $(TESTLIBSO)
	$(CC) $(filter-out -MMD -MP,$(CFLAGS)) -MMD -MP -MF $@$(call test_dep_suffix,$*) $(RELFLAGS) $(RELLDFLAGS) -Wl,--as-needed -Wl,-rpath,"$(CURDIR)/build" \
		$(SRC_INCLUDES) $(PKG_CFLAGS) $(TEST_CPPFLAGS) -o $@ $< $(TESTLIBSO) $(PKG_LIBS)

TESTRUNNER  := build/test-runner

$(TESTRUNNER): tests/support/runner.c | build
	$(CC) -std=c17 -Wall -Wextra -Wpedantic -O2 -pthread -o $@ $<

define run_test_suite
	@$(2) ./$(TESTRUNNER) --schema-dir "$(CURDIR)/build/schemas" $(3) $(RUNNER_FLAGS) $(1)
endef

NEEDED_BIN := $(if $(filter build/tests/test-cli build/tests/test-display-guard,$(SELECTED_TESTBINS)),$(TESTBIN),)

# Tests never write to the real data directory and never touch the network.
# build/test-runner strips host display variables and starts a private headless
# display backend (weston, gtk4-broadwayd, or Xvfb) so UI tests run off-screen
# without touching the developer's desktop; display tests skip if none exists.
test: $(if $(SRCS),$(NEEDED_BIN) $(TESTLIBSO)) $(TESTRUNNER) $(SELECTED_TESTBINS) $(SCHEMA_COMPILED) $(DESKTOP_OUT)
	$(call run_test_suite,$(SELECTED_TESTBINS),,)

test-list:
	@printf '%s\n' $(notdir $(SELECTED_TESTBINS))

# Require a private headless display backend (exit 77 if none is available).
test-display: $(if $(SRCS),$(NEEDED_BIN) $(TESTLIBSO)) $(TESTRUNNER) $(SELECTED_TESTBINS) $(SCHEMA_COMPILED) $(DESKTOP_OUT)
	$(call run_test_suite,$(SELECTED_TESTBINS),,--require-display)

# Smoke-test an installed Flatpak without launching Minecraft. The test checks
# the packaged command, sandbox data directory, and host-data isolation. It is
# deliberately local: automated tests must not contact Mojang services.
test-flatpak-runtime:
	@if ! command -v flatpak >/dev/null 2>&1; then \
		echo "SKIP test-flatpak-runtime: flatpak is unavailable"; exit 77; \
	fi
	@if ! flatpak info io.github.nuvashalauncher.nuvashalauncher >/dev/null 2>&1; then \
		echo "SKIP test-flatpak-runtime: application is not installed"; exit 77; \
	fi
	@set -eu; \
	version=$$(flatpak run io.github.nuvashalauncher.nuvashalauncher --version); \
	test "$$version" = "Nuvasha Launcher $(VERSION)"; \
	flatpak run io.github.nuvashalauncher.nuvashalauncher --list-instances >/dev/null; \
	flatpak run io.github.nuvashalauncher.nuvashalauncher --list-accounts >/dev/null; \
	flatpak run --command=sh io.github.nuvashalauncher.nuvashalauncher -c '\
		set -eu; \
		test -f /app/share/locale/es_AR/LC_MESSAGES/nuvashalauncher.mo; \
		test -w "$$XDG_DATA_HOME"; \
		probe="$$XDG_DATA_HOME/.runtime-smoke"; \
		printf flatpak-runtime > "$$probe"; \
		test "$$(cat "$$probe")" = flatpak-runtime; \
		rm -f "$$probe"; \
		! test -e "$$HOME/.local/share/nuvashalauncher/accounts.json"'; \
	echo "PASS Flatpak runtime smoke test"

# Same tests, but every test and every src object is built with
# AddressSanitizer and UndefinedBehaviorSanitizer into build-debug/.
$(TESTLIBDBGA): $(TESTLIBDBGOBJS) | build-debug
	rm -f $@
	$(AR) rcs $@ $(TESTLIBDBGOBJS)

$(TESTDBGBINS): build-debug/tests/%: $$(test_source_$$*) Makefile $(TESTLIBDBGA) $(RESOURCE_DBG_O) | build-debug/tests
	$(CC) $(filter-out -MMD -MP,$(CFLAGS)) -MMD -MP -MF $@$(call test_dep_suffix,$*) $(DBGFLAGS) -Wl,--as-needed $(SRC_INCLUDES) $(PKG_CFLAGS) \
		$(TEST_DBG_CPPFLAGS) -o $@ $< $(RESOURCE_DBG_O) $(TESTLIBDBGA) $(PKG_LIBS)

# Tests that spawn the launcher use the sanitized binary with the isolated secret store.
test-debug: $(if $(SRCS),$(TESTDBGBIN)) $(TESTRUNNER) $(SELECTED_TESTDBGBINS) $(SCHEMA_COMPILED) $(DESKTOP_OUT)
	$(call run_test_suite,$(SELECTED_TESTDBGBINS),ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 LSAN_OPTIONS=detect_leaks=1:exitcode=1:suppressions="$(CURDIR)/tests/support/gtk-lsan.supp",--debug)

# LeakSanitizer is included with the Linux AddressSanitizer runtime and is
# enabled explicitly in test-debug above. Keep test-lsan as an alias so
# existing scripts and CI invocations continue to work.
test-lsan: test-debug

ANALYZER_STAMPS := $(patsubst %.c,build/.analyzer/%.stamp,$(SRCS))
ANALYZER_DEPS   := $(ANALYZER_STAMPS:.stamp=.d)

build/.analyzer:
	@mkdir -p $@

build/.analyzer/%.stamp: %.c $(SCHEMA_COMPILED) | build/.analyzer
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) -std=c17 -Wall -Wextra -Wpedantic -Werror -Wno-overlength-strings -fanalyzer -MMD -MP -MF $(@:.stamp=.d) -c -o /dev/null \
		$(PKG_CFLAGS) $(SRC_INCLUDES) $<
	@touch $@

static-analysis: $(ANALYZER_STAMPS)

PO_LOCATION ?= file
POT_FILE    := build/nuvashalauncher.pot

pot: | build
	xgettext --from-code=UTF-8 --keyword=_ --keyword=N_ --keyword=ngettext:1,2 \
		--add-location=$(PO_LOCATION) \
		--files-from=po/POTFILES.in --output=$(POT_FILE)

po-update: check-potfiles pot
	@for po in po/*.po; do \
		msgmerge --update --backup=none --quiet \
			--add-location=$(PO_LOCATION) "$$po" $(POT_FILE); \
	done
	@echo "Updated $$(ls po/*.po | wc -l) translation catalogs"

check-potfiles:
	@set -e; missing=0; \
	for f in $$(find src -name '*.c' | sort); do \
		if ! grep -Fxq "$$f" po/POTFILES.in; then \
			echo "Missing from po/POTFILES.in: $$f"; missing=1; \
		fi; \
	done; \
	for f in resources/ui/*.ui; do \
		if grep -q 'translatable="yes"' "$$f" && ! grep -Fxq "$$f" po/POTFILES.in; then \
			echo "Missing translatable UI file from po/POTFILES.in: $$f"; missing=1; \
		fi; \
	done; \
	while IFS= read -r line; do \
		case "$$line" in ""|\#*) continue;; esac; \
		if ! test -f "$$line"; then \
			echo "Nonexistent file in po/POTFILES.in: $$line"; missing=1; \
		fi; \
	done < po/POTFILES.in; \
	test $$missing -eq 0 && echo "PASS po/POTFILES.in is up to date"

install: $(if $(SRCS),$(BIN)) $(LOCALE_MOS) $(SCHEMA_COMPILED) $(DESKTOP_OUT) $(METAINFO_OUT) $(DBUS_SERVICE_OUT)
	install -Dm755 $(BIN) "$(DESTDIR)$(PREFIX)/bin/nuvashalauncher"
	install -Dm644 resources/fallback.png "$(DESTDIR)$(PREFIX)/share/nuvashalauncher/fallback.png"
	install -Dm644 $(DESKTOP_OUT) \
		"$(DESTDIR)$(PREFIX)/share/applications/io.github.nuvashalauncher.nuvashalauncher.desktop"
	install -Dm644 $(DBUS_SERVICE_OUT) \
		"$(DESTDIR)$(PREFIX)/share/dbus-1/services/io.github.nuvashalauncher.nuvashalauncher.service"
	install -Dm644 data/man/nuvashalauncher.1 "$(DESTDIR)$(PREFIX)/share/man/man1/nuvashalauncher.1"
	install -Dm644 data/completions/nuvashalauncher.bash \
		"$(DESTDIR)$(PREFIX)/share/bash-completion/completions/nuvashalauncher"
	install -Dm644 data/desktop/io.github.nuvashalauncher.nuvashalauncher.mime.xml \
		"$(DESTDIR)$(PREFIX)/share/mime/packages/io.github.nuvashalauncher.nuvashalauncher.xml"
	install -Dm644 data/icons/scalable/apps/io.github.nuvashalauncher.nuvashalauncher.svg \
		"$(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/io.github.nuvashalauncher.nuvashalauncher.svg"
	install -Dm644 data/icons/symbolic/apps/io.github.nuvashalauncher.nuvashalauncher-symbolic.svg \
		"$(DESTDIR)$(PREFIX)/share/icons/hicolor/symbolic/apps/io.github.nuvashalauncher.nuvashalauncher-symbolic.svg"
	install -Dm644 data/icons/scalable/actions/export-symbolic.svg \
		"$(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/actions/export-symbolic.svg"
	install -Dm644 data/icons/scalable/actions/import-symbolic.svg \
		"$(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/actions/import-symbolic.svg"
	install -Dm644 data/icons/scalable/actions/external-link-symbolic.svg \
		"$(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/actions/external-link-symbolic.svg"
	install -Dm644 $(METAINFO_OUT) \
		"$(DESTDIR)$(PREFIX)/share/metainfo/io.github.nuvashalauncher.nuvashalauncher.metainfo.xml"
	install -Dm644 $(SCHEMA_XML) \
		"$(DESTDIR)$(PREFIX)/share/glib-2.0/schemas/io.github.nuvashalauncher.nuvashalauncher.gschema.xml"
	@for lang in $(LOCALES); do \
		install -Dm644 build/locale/$$lang/LC_MESSAGES/nuvashalauncher.mo \
			"$(DESTDIR)$(PREFIX)/share/locale/$$lang/LC_MESSAGES/nuvashalauncher.mo"; \
	done
	@if test -z "$(DESTDIR)"; then \
		schema_dir="$(PREFIX)/share/glib-2.0/schemas"; \
		if command -v glib-compile-schemas >/dev/null 2>&1; then \
			glib-compile-schemas "$$schema_dir"; \
		fi; \
		desktop_dir="$(PREFIX)/share/applications"; \
		if command -v update-desktop-database >/dev/null 2>&1; then \
			update-desktop-database "$$desktop_dir"; \
		fi; \
		mime_dir="$(PREFIX)/share/mime"; \
		if command -v update-mime-database >/dev/null 2>&1; then \
			update-mime-database "$$mime_dir"; \
		fi; \
		icon_dir="$(PREFIX)/share/icons/hicolor"; \
		if command -v gtk-update-icon-cache >/dev/null 2>&1 && test -f "$$icon_dir/index.theme"; then \
			gtk-update-icon-cache -f -t "$$icon_dir"; \
		fi; \
	fi

# The same list the install loop uses, so the catalogs go back out with
# the rest of the launcher.
uninstall:
	rm -f "$(DESTDIR)$(PREFIX)/bin/nuvashalauncher"
	rm -f "$(DESTDIR)$(PREFIX)/share/nuvashalauncher/fallback.png"
	rmdir --ignore-fail-on-non-empty "$(DESTDIR)$(PREFIX)/share/nuvashalauncher" 2>/dev/null || true
	rm -f "$(DESTDIR)$(PREFIX)/share/applications/io.github.nuvashalauncher.nuvashalauncher.desktop"
	rm -f "$(DESTDIR)$(PREFIX)/share/dbus-1/services/io.github.nuvashalauncher.nuvashalauncher.service"
	rm -f "$(DESTDIR)$(PREFIX)/share/man/man1/nuvashalauncher.1"
	rm -f "$(DESTDIR)$(PREFIX)/share/bash-completion/completions/nuvashalauncher"
	rm -f "$(DESTDIR)$(PREFIX)/share/mime/packages/io.github.nuvashalauncher.nuvashalauncher.xml"
	rm -f "$(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/io.github.nuvashalauncher.nuvashalauncher.svg"
	rm -f "$(DESTDIR)$(PREFIX)/share/icons/hicolor/symbolic/apps/io.github.nuvashalauncher.nuvashalauncher-symbolic.svg"
	rm -f "$(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/actions/export-symbolic.svg"
	rm -f "$(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/actions/import-symbolic.svg"
	rm -f "$(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/actions/external-link-symbolic.svg"
	rm -f "$(DESTDIR)$(PREFIX)/share/metainfo/io.github.nuvashalauncher.nuvashalauncher.metainfo.xml"
	rm -f "$(DESTDIR)$(PREFIX)/share/glib-2.0/schemas/io.github.nuvashalauncher.nuvashalauncher.gschema.xml"
	@for lang in $(LOCALES); do \
		rm -f "$(DESTDIR)$(PREFIX)/share/locale/$$lang/LC_MESSAGES/nuvashalauncher.mo"; \
	done
	@if test -z "$(DESTDIR)"; then \
		schema_dir="$(PREFIX)/share/glib-2.0/schemas"; \
		if test -d "$$schema_dir" && command -v glib-compile-schemas >/dev/null 2>&1; then \
			glib-compile-schemas "$$schema_dir"; \
		fi; \
		desktop_dir="$(PREFIX)/share/applications"; \
		if test -d "$$desktop_dir" && command -v update-desktop-database >/dev/null 2>&1; then \
			update-desktop-database "$$desktop_dir"; \
		fi; \
		mime_dir="$(PREFIX)/share/mime"; \
		if test -d "$$mime_dir" && command -v update-mime-database >/dev/null 2>&1; then \
			update-mime-database "$$mime_dir"; \
		fi; \
		icon_dir="$(PREFIX)/share/icons/hicolor"; \
		if test -f "$$icon_dir/index.theme" && command -v gtk-update-icon-cache >/dev/null 2>&1; then \
			gtk-update-icon-cache -f -t "$$icon_dir"; \
		fi; \
	fi

WEBSITE_UTIL_DIR := src/core/util
WEBSITE_SRCS := website/src/build.c website/src/render.c website/src/man.c \
                $(addprefix $(WEBSITE_UTIL_DIR)/,fs.c fs-tree.c task.c)
WEBSITE_HEADERS := website/src/render.h $(addprefix $(WEBSITE_UTIL_DIR)/,fs.h task.h task-private.h)
WEBSITE_PKGS := gio-2.0 libxml-2.0 md4c-html
WEBSITE_CFLAGS := $(filter-out -MMD -MP,$(CFLAGS))

build/nuvasha-website: $(WEBSITE_SRCS) $(WEBSITE_HEADERS) Makefile | build
	$(PKG_CONFIG) --print-errors --exists $(WEBSITE_PKGS)
	$(CC) $(WEBSITE_CFLAGS) -I$(WEBSITE_UTIL_DIR) -DWEBSITE_SOURCE_ROOT='"$(CURDIR)"' \
		$$($(PKG_CONFIG) --cflags $(WEBSITE_PKGS)) $(LDFLAGS) -o $@ $(WEBSITE_SRCS) \
		$$($(PKG_CONFIG) --libs $(WEBSITE_PKGS))

build/nuvasha-website-server: website/src/serve.c Makefile | build
	$(PKG_CONFIG) --print-errors --exists libsoup-3.0
	$(CC) $(WEBSITE_CFLAGS) $$($(PKG_CONFIG) --cflags libsoup-3.0) \
		$(LDFLAGS) -o $@ $< $$($(PKG_CONFIG) --libs libsoup-3.0)

website: build/nuvasha-website
	./build/nuvasha-website

website-serve: website build/nuvasha-website-server
	./build/nuvasha-website-server website/build

help:
	@echo "Nuvasha Launcher build targets:"
	@echo "  make -j\$$(nproc)               Build release binary, locales, and schemas in parallel"
	@echo "  make test [FLAGS]             Run unit/integration tests (compact & live-streamed)"
	@echo "  make test-debug [FLAGS]       Run tests with ASan + UBSan + LSan"
	@echo "  make test-list [TESTS=...]    List available test binaries"
	@echo "  make test-display             Run tests requiring a private headless display backend"
	@echo "  make static-analysis          Run GCC -fanalyzer across every source file"
	@echo "  make check-potfiles           Verify po/POTFILES.in matches translatable files"
	@echo "  make po-update                Refresh po/*.po catalogs from current sources"
	@echo "  make website                  Build the website into website/build/"
	@echo "  make website-serve            Build the website and serve it on http://localhost:8000"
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
	rm -rf build build-debug website/build *.flatpak *.rpm *.deb *.tar.gz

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

build/locale/%/LC_MESSAGES/nuvashalauncher.mo: po/%.po
	mkdir -p $(dir $@)
	msgfmt -o $@ $<

ifeq ($(NEEDS_BUILD),1)
-include $(RELDEPS) $(DBGDEPS) $(TESTDEPS) $(TESTDBGDEPS) build/test-secret-store.d build-debug/test-secret-store.d $(ANALYZER_DEPS)
endif
