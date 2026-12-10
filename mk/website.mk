# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only
#
# Static website generator and local preview server rules.

WEBSITE_UTIL_DIR := src/core/util
WEBSITE_SRCS := website/src/build.c website/src/render.c website/src/man.c \
                $(addprefix $(WEBSITE_UTIL_DIR)/,fs.c fs-tree.c task.c)
WEBSITE_HEADERS := website/src/render.h $(addprefix $(WEBSITE_UTIL_DIR)/,fs.h task.h task-private.h)
WEBSITE_PKGS := gio-2.0 libxml-2.0 md4c-html
WEBSITE_CFLAGS := $(filter-out -MMD -MP,$(CFLAGS))

build/nuvasha-website: $(WEBSITE_SRCS) $(WEBSITE_HEADERS) Makefile mk/website.mk | build
	$(PKG_CONFIG) --print-errors --exists $(WEBSITE_PKGS)
	$(CC) $(WEBSITE_CFLAGS) -Isrc/core -DWEBSITE_SOURCE_ROOT='"$(CURDIR)"' \
		$$($(PKG_CONFIG) --cflags $(WEBSITE_PKGS)) $(LDFLAGS) -o $@ $(WEBSITE_SRCS) \
		$$($(PKG_CONFIG) --libs $(WEBSITE_PKGS))

build/nuvasha-website-server: website/src/serve.c Makefile mk/website.mk | build
	$(PKG_CONFIG) --print-errors --exists libsoup-3.0
	$(CC) $(WEBSITE_CFLAGS) $$($(PKG_CONFIG) --cflags libsoup-3.0) \
		$(LDFLAGS) -o $@ $< $$($(PKG_CONFIG) --libs libsoup-3.0)

website: build/nuvasha-website
	./build/nuvasha-website

website-serve: website build/nuvasha-website-server
	./build/nuvasha-website-server website/build

build/nuvasha-capture-media: website/tools/capture-media.c $(TESTLIBSO) Makefile mk/website.mk | build
	$(CC) $(filter-out -MMD -MP,$(CFLAGS)) $(RELFLAGS) $(RELLDFLAGS) -Wl,--as-needed -Wl,-rpath,"$(CURDIR)/build" \
		$(SRC_INCLUDES) $(PKG_CFLAGS) -o $@ $< $(TESTLIBSO) $(PKG_LIBS)

screenshots: build/nuvasha-capture-media
	bash website/tools/capture-media.sh screenshots

showcase: build/nuvasha-capture-media
	bash website/tools/capture-media.sh showcase

website-media: build/nuvasha-capture-media
	bash website/tools/capture-media.sh all
