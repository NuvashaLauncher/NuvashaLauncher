# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only
#
# Translation catalog rules.

PO_LOCATION ?= file
POT_FILE    := build/nuvashalauncher.pot

pot: | build
	xgettext --from-code=UTF-8 --keyword=_ --keyword=N_ --keyword=ngettext:1,2 --keyword=g_dpgettext2:2c,3 \
		--add-location=$(PO_LOCATION) \
		--files-from=po/POTFILES.in --output=$(POT_FILE)

po-update: check-potfiles pot
	@for po in po/*.po; do \
		msgmerge --update --backup=none --quiet \
			--add-location=$(PO_LOCATION) "$$po" $(POT_FILE); \
	done
	@echo "Updated $$(ls po/*.po | wc -l) translation catalogs"

check-translations: check-potfiles
	@set -e; for lang in $(LOCALES); do \
		msgfmt --check -o /dev/null "po/$$lang.po"; \
	done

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

build/locale/%/LC_MESSAGES/nuvashalauncher.mo: po/%.po
	mkdir -p $(dir $@)
	msgfmt -o $@ $<
