ZIG ?= $(shell command -v zig 2>/dev/null || echo $(HOME)/.local/opt/zig-x86_64-linux-0.17.1/zig)
PSH ?= $(shell command -v powershell.exe 2>/dev/null || echo /mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe)
WINCC := $(ZIG) cc -target x86_64-windows-gnu
CFLAGS := -std=c11 -O2 -Wall -Wextra -finput-charset=UTF-8 -Isrc

.PHONY: all test smoke run clean
.DEFAULT_GOAL := all
build:
	@mkdir -p build
build/app.res: src/app.rc src/app.manifest src/app.ico src/resource.h | build
	cd src && $(ZIG) rc app.rc ../build/app.res
build/test_logic.exe: tests/test_logic.c src/logic.c src/logic.h | build
	$(WINCC) $(CFLAGS) tests/test_logic.c src/logic.c -o $@
build/test_settings.exe: tests/test_settings.c src/settings.c src/settings.h src/logic.c src/logic.h | build
	$(WINCC) $(CFLAGS) tests/test_settings.c src/settings.c src/logic.c -o $@
test: build/test_logic.exe build/test_settings.exe
	./build/test_logic.exe
	./build/test_settings.exe
all: build/PomodoroTimer.exe
smoke: build/test_logic.exe build/test_settings.exe build/PomodoroTimer.exe
	./build/test_logic.exe
	./build/test_settings.exe
	$(PSH) -NoProfile -ExecutionPolicy Bypass -File "$$(wslpath -w tools/smoke.ps1)" -ExePath "$$(wslpath -w build/PomodoroTimer.exe)"
build/PomodoroTimer.exe: src/main.c src/logic.c src/settings.c src/logic.h src/settings.h src/resource.h build/app.res | build
	$(WINCC) $(CFLAGS) -s -municode -Wl,--subsystem,windows \
		src/main.c src/logic.c src/settings.c build/app.res \
		-o $@ -luser32 -lgdi32 -lshell32 -lwinmm -lcomctl32
run: all
	./build/PomodoroTimer.exe
clean:
	rm -rf build
