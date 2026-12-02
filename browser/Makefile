# Unlicense (public domain): see LICENSE in the repository root
#
# make            build ../.work/browser/galley-browser (release, gcc -O2)
# make CC=avcc CFLAGS=-O0 GALDEF=-DGALLEY_SETJMP   fast edit-build loop
# make asan       build with ASan and UBSan (clang)
# make test       run the headless tests (tests/run.sh)
CC      ?= cc
CFLAGS  ?= -O2 -g
GALDEF  ?=
OUT     ?= ../.work/browser
PKGS    := sdl3 freetype2 fontconfig harfbuzz libcurl libwebp libwebpdemux
PKGCF   := $(shell pkg-config --cflags $(PKGS))
PKGLD   := $(shell pkg-config --libs $(PKGS))
WARN    := -Wall -Wextra -Wno-unused-parameter
SRC     := font.c net.c image.c page.c paint.c ui.c main.c
OBJ     := $(SRC:%.c=$(OUT)/%.o) $(OUT)/galley.o

all: $(OUT)/galley-browser

$(OUT)/galley-browser: $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ) $(PKGLD) -lpthread -lm

$(OUT)/%.o: %.c gb.h ../galley.h | $(OUT)
	$(CC) $(CFLAGS) $(GALDEF) $(WARN) $(PKGCF) -c -o $@ $<

$(OUT)/galley.o: galley.c ../galley.h | $(OUT)
	$(CC) $(CFLAGS) $(GALDEF) -c -o $@ galley.c

$(OUT):
	mkdir -p $(OUT)

asan:
	$(MAKE) CC=clang CFLAGS="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer" OUT=../.work/browser-asan

test: all
	./tests/run.sh

clean:
	rm -rf $(OUT) ../.work/browser-asan

.PHONY: all asan test clean
