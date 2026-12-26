CC := i686-w64-mingw32-gcc
CFLAGS := -O2 -Wall -Wextra -fno-ident -fno-builtin
LDFLAGS := -shared -nostdlib -e _DllMain@12 -Wl,--kill-at -Wl,--no-insert-timestamp -s -luser32 -lkernel32 -lgdi32 -lwinmm

.PHONY: all clean

all: dist/mgq_pad.dll

dist/mgq_pad.dll: src/mgq_pad.c
	@mkdir -p dist
	$(CC) $(CFLAGS) $< -o $@ $(LDFLAGS)

clean:
	rm -f dist/mgq_pad.dll
