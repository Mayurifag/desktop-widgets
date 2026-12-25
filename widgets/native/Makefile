CC ?= cc
CLANG ?= clang
FORMAT ?= clang-format
packages = gio-2.0 libcurl libgit2 json-c pangocairo
sources = registry.c $(wildcard core/*.c widgets/*.c)
headers = desktop.h widget.h $(wildcard widgets/*.h)
target = desktop-widgets
warnings = -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wformat=2 -Werror
flags = -std=c23 $(warnings) -O3 -flto -march=native

ifeq ($(OS),Windows_NT)
target := desktop-widgets.exe
sources += platforms/windows/windows.c
packages += icu-i18n
libs = -mwindows -ldwmapi -lsetupapi -lpsapi -lwtsapi32 -luuid
else ifeq ($(shell uname -s),Darwin)
sources += platforms/macos/mac.c platforms/macos/mac-stats.c
packages += cairo-quartz
flags := $(filter-out -march=native,$(flags)) -mcpu=native
defines = -D_DARWIN_C_SOURCE
libs = -framework AppKit -framework IOKit -framework CoreServices -lobjc
else
sources += platforms/linux/linux.c
defines = -D_DEFAULT_SOURCE
packages += gtk-layer-shell-0 gtk+-wayland-3.0 wayland-client
endif

$(target): $(sources) $(headers) registry.def Makefile
	pkg-config --exists --print-errors $(packages)
	$(CC) $(flags) $(defines) -I. $(CFLAGS) $(sources) $$(pkg-config --cflags --libs $(packages)) $(libs) -lm $(LDFLAGS) -o $@

.PHONY: check
check: $(target)
	$(FORMAT) --dry-run --Werror registry.c core/*.c widgets/*.c platforms/*/*.c $(headers)
	cppcheck -q --std=c23 --enable=warning,performance,portability --error-exitcode=1 --check-level=exhaustive \
		$(defines) -I. $$(pkg-config --cflags-only-I glib-2.0) $(sources)
	$(CLANG) --analyze -Xanalyzer -analyzer-werror -Xanalyzer -analyzer-output=text \
		$(flags) $(defines) -I. $(CFLAGS) $$(pkg-config --cflags $(packages)) $(sources)
