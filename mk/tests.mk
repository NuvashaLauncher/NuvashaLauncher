# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only
#
# Test suite, sanitizer, and static analysis rules.

# Tests link the src files they need; src/main.c is excluded because it
# owns main().
TESTLIBSRCS := $(filter-out src/main.c,$(SRCS))
CORESRCS    := $(filter src/core/%,$(SRCS))
SECRET_STORE_OBJ := src/core/accounts/secret-store.o
CORELIBOBJS := $(filter-out build/$(SECRET_STORE_OBJ),$(patsubst %.c,build/%.o,$(CORESRCS))) build/test-secret-store.o
CORELIBDBGOBJS := $(filter-out build-debug/$(SECRET_STORE_OBJ),$(patsubst %.c,build-debug/%.o,$(CORESRCS))) build-debug/test-secret-store.o
TESTLIBOBJS := $(filter-out build/$(SECRET_STORE_OBJ),$(patsubst %.c,build/%.o,$(TESTLIBSRCS))) build/test-secret-store.o
TESTLIBDBGOBJS := $(filter-out build-debug/$(SECRET_STORE_OBJ),$(patsubst %.c,build-debug/%.o,$(TESTLIBSRCS))) build-debug/test-secret-store.o
TESTBIN     := build/nuvashalauncher-test
TESTDBGBIN  := build-debug/nuvashalauncher-test
CORELIB     := build/libnuvasha-core.a
CORELIBDBG  := build-debug/libnuvasha-core.a
TESTLIBSO   := build/libnuvashalauncher.so
TESTLIBDBGA := build-debug/libnuvashalauncher.a
TESTSRCS    := $(shell find tests -path tests/fixtures -prune -o -type f -name 'test-*.c' -print)
TESTNAMES   := $(basename $(sort $(notdir $(TESTSRCS))))
ifneq ($(words $(TESTSRCS)),$(words $(TESTNAMES)))
$(error Test source basenames must be unique under tests/)
endif
$(foreach source,$(TESTSRCS),$(eval test_source_$(basename $(notdir $(source))) := $(source)))
# Pure core/project tests link ONLY against libnuvasha-core.a + CORE_PKG_LIBS
# (no GTK, libadwaita, or epoxy), enforcing link-time core isolation.
UI_CORE_TEST_EXCEPTIONS := test-errors test-modpack-export
CORE_TESTSRCS := $(filter tests/core/% tests/project/%,$(TESTSRCS))
CORE_TESTNAMES := $(filter-out $(UI_CORE_TEST_EXCEPTIONS),$(basename $(sort $(notdir $(CORE_TESTSRCS)))))
UI_TESTNAMES := $(filter-out $(CORE_TESTNAMES),$(TESTNAMES))
CORE_TESTBINS := $(addprefix build/tests/,$(CORE_TESTNAMES))
UI_TESTBINS := $(addprefix build/tests/,$(UI_TESTNAMES))
TESTBINS    := $(addprefix build/tests/,$(TESTNAMES))
CORE_TESTDBGBINS := $(addprefix build-debug/tests/,$(CORE_TESTNAMES))
UI_TESTDBGBINS := $(addprefix build-debug/tests/,$(UI_TESTNAMES))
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

$(TESTBIN): $(filter-out build/$(SECRET_STORE_OBJ),$(RELOBJS)) build/test-secret-store.o | build
	$(CC) $(RELFLAGS) $(RELLDFLAGS) -o $@ $^ $(PKG_LIBS)

$(TESTDBGBIN): $(filter-out build-debug/$(SECRET_STORE_OBJ),$(DBGOBJS)) build-debug/test-secret-store.o | build-debug
	$(CC) $(DBGFLAGS) -o $@ $^ $(PKG_LIBS)

TESTCFLAGS  := -O1 -fstack-protector-strong -ffunction-sections -fdata-sections -fPIC
TESTLDFLAGS := -pie -Wl,-z,relro,-z,now -Wl,--gc-sections -Wl,--as-needed -Wl,-Bsymbolic-functions

build/test-secret-store.o: src/core/accounts/secret-store.c | build
	$(CC) $(CPPFLAGS) $(CORE_INCLUDES) -DG_LOG_DOMAIN=\"nuvashalauncher-core\" -DNUVASHALAUNCHER_TEST_BUILD $(CFLAGS) $(TESTCFLAGS) $(CORE_PKG_CFLAGS) -c -o $@ $<

build-debug/test-secret-store.o: src/core/accounts/secret-store.c | build-debug
	$(CC) $(CPPFLAGS) $(CORE_INCLUDES) -DG_LOG_DOMAIN=\"nuvashalauncher-core\" -DNUVASHALAUNCHER_TEST_BUILD $(CFLAGS) $(DBGFLAGS) $(CORE_PKG_CFLAGS) -c -o $@ $<

$(CORELIB): $(CORELIBOBJS) | build
	rm -f $@
	$(AR) rcs $@ $(CORELIBOBJS)

$(TESTLIBSO): $(TESTLIBOBJS) $(RESOURCE_O) | build
	$(CC) $(RELFLAGS) $(LDFLAGS) -shared -o $@ $(TESTLIBOBJS) $(RESOURCE_O) $(PKG_LIBS)

TEST_CPPFLAGS_BASE := -Itests/support -Itests/core/minecraft -Itests/core/modpack \
	-DNUVASHALAUNCHER_DATA_DIR=\"$(CURDIR)/data\" \
	-DNUVASHALAUNCHER_SOURCE_DATA_DIR=\"$(CURDIR)/data\" \
	-DNUVASHALAUNCHER_SOURCE_RESOURCE_DIR=\"$(CURDIR)/resources\" \
	-DNUVASHALAUNCHER_BUILD_DIR=\"$(CURDIR)/build\" \
	-DNUVASHALAUNCHER_BUILD_SCHEMA_DIR=\"$(CURDIR)/build/schemas\" \
	-DNUVASHALAUNCHER_TEST_FIXTURES=\"$(CURDIR)/tests/fixtures\" \
	-DNUVASHALAUNCHER_SRC_DIR=\"$(CURDIR)/src\" \
	-DNUVASHALAUNCHER_PO_DIR=\"$(CURDIR)/po\"
TEST_CPPFLAGS := $(TEST_CPPFLAGS_BASE) -DNUVASHALAUNCHER_BIN=\"$(CURDIR)/$(TESTBIN)\"
TEST_DBG_CPPFLAGS := $(TEST_CPPFLAGS_BASE) -DNUVASHALAUNCHER_BIN=\"$(CURDIR)/$(TESTDBGBIN)\"

.SECONDEXPANSION:
$(CORE_TESTBINS): build/tests/%: $$(test_source_$$*) Makefile mk/tests.mk $(CORELIB) | build/tests
	$(CC) $(filter-out -MMD -MP,$(CFLAGS)) -MMD -MP -MF $@$(call test_dep_suffix,$*) $(TESTCFLAGS) $(LDFLAGS) $(TESTLDFLAGS) -Wl,--as-needed \
		$(CORE_INCLUDES) $(CORE_PKG_CFLAGS) $(TEST_CPPFLAGS) -o $@ $< $(CORELIB) $(CORE_PKG_LIBS)

$(UI_TESTBINS): build/tests/%: $$(test_source_$$*) Makefile mk/tests.mk $(TESTLIBSO) | build/tests
	$(CC) $(filter-out -MMD -MP,$(CFLAGS)) -MMD -MP -MF $@$(call test_dep_suffix,$*) $(TESTCFLAGS) $(LDFLAGS) $(TESTLDFLAGS) -Wl,--as-needed -Wl,-rpath,"$(CURDIR)/build" \
		$(SRC_INCLUDES) $(PKG_CFLAGS) $(TEST_CPPFLAGS) -o $@ $< $(TESTLIBSO) $(PKG_LIBS)

TESTRUNNER  := build/test-runner

$(TESTRUNNER): tests/support/runner.c | build
	$(CC) -std=c17 -Wall -Wextra -Wpedantic -O2 -pthread -o $@ $<

define run_test_suite
	@$(2) ./$(TESTRUNNER) --schema-dir "$(CURDIR)/build/schemas" $(3) $(RUNNER_FLAGS) $(1)
endef

NEEDED_BIN := $(if $(filter build/tests/test-cli build/tests/test-display-guard,$(SELECTED_TESTBINS)),$(TESTBIN),)

test: $(if $(SRCS),$(NEEDED_BIN) $(TESTLIBSO)) $(TESTRUNNER) $(SELECTED_TESTBINS) $(SCHEMA_COMPILED) $(DESKTOP_OUT)
	$(call run_test_suite,$(SELECTED_TESTBINS),,)

test-list:
	@printf '%s\n' $(notdir $(SELECTED_TESTBINS))

test-display: $(if $(SRCS),$(NEEDED_BIN) $(TESTLIBSO)) $(TESTRUNNER) $(SELECTED_TESTBINS) $(SCHEMA_COMPILED) $(DESKTOP_OUT)
	$(call run_test_suite,$(SELECTED_TESTBINS),,--require-display)

test-flatpak-runtime:
	@if ! command -v flatpak >/dev/null 2>&1; then \
		echo "SKIP test-flatpak-runtime: flatpak is unavailable"; exit 0; \
	fi
	@if ! flatpak info io.github.nuvashalauncher.nuvashalauncher >/dev/null 2>&1; then \
		echo "SKIP test-flatpak-runtime: application is not installed"; exit 0; \
	fi
	@set -eu; \
	version=$$(flatpak run io.github.nuvashalauncher.nuvashalauncher --version); \
	test "$$version" = "Nuvasha Launcher $(VERSION)"; \
	flatpak run io.github.nuvashalauncher.nuvashalauncher --list-instances >/dev/null; \
	if [ -n "$${DBUS_SESSION_BUS_ADDRESS:-}" ]; then \
		flatpak run io.github.nuvashalauncher.nuvashalauncher --list-accounts >/dev/null; \
	fi; \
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

$(CORELIBDBG): $(CORELIBDBGOBJS) | build-debug
	rm -f $@
	$(AR) rcs $@ $(CORELIBDBGOBJS)

$(TESTLIBDBGA): $(TESTLIBDBGOBJS) | build-debug
	rm -f $@
	$(AR) rcs $@ $(TESTLIBDBGOBJS)

$(CORE_TESTDBGBINS): build-debug/tests/%: $$(test_source_$$*) Makefile mk/tests.mk $(CORELIBDBG) | build-debug/tests
	$(CC) $(filter-out -MMD -MP,$(CFLAGS)) -MMD -MP -MF $@$(call test_dep_suffix,$*) $(DBGFLAGS) $(LDFLAGS) -Wl,--as-needed $(CORE_INCLUDES) $(CORE_PKG_CFLAGS) \
		$(TEST_DBG_CPPFLAGS) -o $@ $< $(CORELIBDBG) $(CORE_PKG_LIBS)

$(UI_TESTDBGBINS): build-debug/tests/%: $$(test_source_$$*) Makefile mk/tests.mk $(TESTLIBDBGA) $(RESOURCE_DBG_O) | build-debug/tests
	$(CC) $(filter-out -MMD -MP,$(CFLAGS)) -MMD -MP -MF $@$(call test_dep_suffix,$*) $(DBGFLAGS) $(LDFLAGS) -Wl,--as-needed $(SRC_INCLUDES) $(PKG_CFLAGS) \
		$(TEST_DBG_CPPFLAGS) -o $@ $< $(RESOURCE_DBG_O) $(TESTLIBDBGA) $(PKG_LIBS)

test-debug: $(if $(SRCS),$(TESTDBGBIN)) $(TESTRUNNER) $(SELECTED_TESTDBGBINS) $(SCHEMA_COMPILED) $(DESKTOP_OUT)
	$(call run_test_suite,$(SELECTED_TESTDBGBINS),ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 LSAN_OPTIONS=detect_leaks=1:exitcode=1:suppressions="$(CURDIR)/tests/support/gtk-lsan.supp",--debug)

test-lsan: test-debug

ANALYZER_STAMPS := $(patsubst %.c,build/.analyzer/%.stamp,$(SRCS))
ANALYZER_DEPS   := $(ANALYZER_STAMPS:.stamp=.d)

build/.analyzer:
	@mkdir -p $@

build/.analyzer/src/core/%.stamp: src/core/%.c $(SCHEMA_COMPILED) | build/.analyzer
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CORE_INCLUDES) -DG_LOG_DOMAIN=\"nuvashalauncher-core\" -std=c17 -Wall -Wextra -Wpedantic -Werror -Wno-overlength-strings -fanalyzer -MMD -MP -MF $(@:.stamp=.d) -c -o /dev/null \
		$(CORE_PKG_CFLAGS) $<
	@touch $@

build/.analyzer/src/cli/%.stamp: src/cli/%.c $(SCHEMA_COMPILED) | build/.analyzer
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CLI_INCLUDES) -DG_LOG_DOMAIN=\"nuvashalauncher-cli\" -std=c17 -Wall -Wextra -Wpedantic -Werror -Wno-overlength-strings -fanalyzer -MMD -MP -MF $(@:.stamp=.d) -c -o /dev/null \
		$(CORE_PKG_CFLAGS) $<
	@touch $@

build/.analyzer/%.stamp: %.c $(SCHEMA_COMPILED) | build/.analyzer
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(SRC_INCLUDES) -DG_LOG_DOMAIN=\"nuvashalauncher-ui\" -std=c17 -Wall -Wextra -Wpedantic -Werror -Wno-overlength-strings -fanalyzer -MMD -MP -MF $(@:.stamp=.d) -c -o /dev/null \
		$(PKG_CFLAGS) $<
	@touch $@

build/.analyzer/website/src/%.stamp: website/src/%.c | build/.analyzer
	@mkdir -p $(@D)
	@if $(PKG_CONFIG) --exists gio-2.0 libxml-2.0 md4c-html; then \
		$(CC) -Isrc/core -DWEBSITE_SOURCE_ROOT='"$(CURDIR)"' -std=c17 -Wall -Wextra -Wpedantic -Werror -Wno-overlength-strings -fanalyzer -MMD -MP -MF $(@:.stamp=.d) -c -o /dev/null \
			$$($(PKG_CONFIG) --cflags gio-2.0 libxml-2.0 md4c-html) $< && \
		touch $@; \
	fi

WEBSITE_ANALYZER_STAMPS := $(patsubst %.c,build/.analyzer/%.stamp,website/src/build.c website/src/render.c website/src/man.c)

static-analysis: $(ANALYZER_STAMPS) $(WEBSITE_ANALYZER_STAMPS)
