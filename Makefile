CC := i686-w64-mingw32-gcc
CFLAGS := -O2 -Wall -Wextra -fno-ident -fno-builtin
LDFLAGS := -shared -nostdlib -e _DllMain@12 -Wl,--kill-at -Wl,--no-insert-timestamp -s -luser32 -lkernel32 -lgdi32 -lwinmm

.PHONY: all clean

all: dist/mgq_pad.dll dist/nsogg2.dll

dist/mgq_pad.dll: src/mgq_pad.c
	@mkdir -p dist
	$(CC) $(CFLAGS) $< -o $@ $(LDFLAGS)

dist/nsogg2.dll: src/mgq_loader.c
	@mkdir -p dist
	$(CC) $(CFLAGS) $< -o $@ -shared -nostdlib -e _DllMain@12 -Wl,--kill-at -Wl,--no-insert-timestamp -s -lkernel32

clean:
	@if [ -e dist/mgq_pad.dll ]; then rm -- dist/mgq_pad.dll; fi
	@if [ -e dist/nsogg2.dll ]; then rm -- dist/nsogg2.dll; fi

.PHONY: display-test
display-test: tests/display.c src/mgq_pad.c
	@mkdir -p dist
	$(CC) $(CFLAGS) $< -o dist/display-test.exe -luser32 -lkernel32 -lgdi32 -lwinmm
