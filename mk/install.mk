# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only
#
# System installation and uninstallation rules.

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
