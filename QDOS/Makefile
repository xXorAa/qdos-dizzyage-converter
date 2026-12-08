QDOS_CC ?= qdos-gcc
HOST_CC ?= cc
GAME_ZIP ?= ../DizzyBelowTheOcean.zip
GAME_PAK ?= dizzy.pak
QDOS_LIBDIR ?= $(abspath $(dir $(shell command -v $(QDOS_CC)))/../share/qdos/lib)
QDOS_CFLAGS ?= -m68000 -O2 -Wall
ZLIB = ../Libs/zlib
ZLIB_HEADERS = $(wildcard $(ZLIB)/*.h)
ZLIB_SOURCES = $(addprefix $(ZLIB)/,adler32.c crc32.c infblock.c infcodes.c inffast.c \
               inflate.c inftrees.c infutil.c uncompr.c zutil.c)

ENGINE = .qdos-build/dizzyage

GS_RUNTIME = gs/native68k.c gs/bytecode.c gs/compiler.c gs/machine.c gs/values.c
GS_RUNTIME_HEADERS = gs/runtime.h gs/runtime_private.h
GS_SOURCES = gs/frontend.c gs/gs_lexer.c gs/gs_parser.c
GS_HEADERS = gs/frontend.h gs/gs_tokens.h gs/gs_constants.h gs/gs_game_constants.h
GS_FLAGS = -I. -Igs

.PHONY: all clean dizzyage
.DEFAULT_GOAL := all
all: dizzy_pak dizzy_map dizzyage dizzy_gscheck

dizzyage: $(ENGINE)

dizzy_pak: pak.c paktool.c pak.h F9PakFormat.h $(ZLIB_SOURCES) $(ZLIB_HEADERS) Makefile
	$(QDOS_CC) $(QDOS_CFLAGS) -I$(ZLIB) \
		-L$(QDOS_LIBDIR) -o $@ pak.c paktool.c $(ZLIB_SOURCES)

dizzy_map: map.c maptool.c map.h DizMapFormat.h Makefile
	$(QDOS_CC) $(QDOS_CFLAGS) -L$(QDOS_LIBDIR) -o $@ map.c maptool.c

player.o: player.c player.h map.h DizPlayerFields.h DizMapFormat.h Makefile
	$(QDOS_CC) $(QDOS_CFLAGS) -c -o $@ player.c

dizzyage.zip: $(ENGINE)
	qlzip -j -Q2 $@ $<

%.zip: %
	qlzip -Q2 $@ $<

$(ENGINE): $(GS_SOURCES) $(GS_HEADERS) $(GS_RUNTIME) $(GS_RUNTIME_HEADERS) explore.c screen.s audio.c audio.h qsound.s action.c action.h map.c map.h resources.c resources.h pak.c pak.h player.o brush.c brush.h cache.c cache.h mode8.h \
		DizMapFormat.h F9PakFormat.h $(ZLIB_SOURCES) $(ZLIB_HEADERS) Makefile
	mkdir -p $(@D)
	$(QDOS_CC) $(QDOS_CFLAGS) $(GS_FLAGS) -I$(ZLIB) \
		-L$(QDOS_LIBDIR) -o $@ explore.c screen.s audio.c qsound.s action.c map.c resources.c pak.c player.o brush.c cache.c \
		$(GS_RUNTIME) $(GS_SOURCES) $(ZLIB_SOURCES)

.dizzy_cachetool: cachetool.c cache.c cache.h brush.c brush.h map.c map.h resources.c resources.h pak.c pak.h mode8.h \
		DizMapFormat.h F9PakFormat.h Makefile
	$(HOST_CC) -O2 -DDIZ_HOST_PNG -o $@ cachetool.c cache.c brush.c map.c resources.c pak.c -lpng -lz

.dizzy_gscompile: gs/compiletool.c $(GS_SOURCES) $(GS_HEADERS) $(GS_RUNTIME) $(GS_RUNTIME_HEADERS) \
		resources.c resources.h pak.c pak.h F9PakFormat.h Makefile
	$(HOST_CC) -O2 $(GS_FLAGS) -o $@ gs/compiletool.c resources.c pak.c $(GS_RUNTIME) $(GS_SOURCES) -lz

dizzy_gscheck: $(GS_SOURCES) $(GS_HEADERS) gs/check.c $(GS_RUNTIME) $(GS_RUNTIME_HEADERS) \
		resources.c resources.h pak.c pak.h F9PakFormat.h \
		$(ZLIB_SOURCES) $(ZLIB_HEADERS) Makefile
	$(QDOS_CC) $(QDOS_CFLAGS) $(GS_FLAGS) -I$(ZLIB) \
		-L$(QDOS_LIBDIR) -o $@ gs/check.c resources.c pak.c $(GS_RUNTIME) $(GS_SOURCES) $(ZLIB_SOURCES)

dizzy_pakfile: $(GAME_ZIP) Makefile
	@set -e; stage=$$(mktemp -d .dizzy-pak.XXXXXX); \
	trap 'rm -rf "$$stage"' EXIT; \
	unzip -p "$(GAME_ZIP)" "$(GAME_PAK)" > "$$stage/dizzy_pakfile"; \
	test -s "$$stage/dizzy_pakfile"; \
	mv "$$stage/dizzy_pakfile" $@

dizzy_below_qdos.zip: $(ENGINE) dizzy_pakfile
	@set -e; stage=$$(mktemp -d .dizzy-zip.XXXXXX); \
	trap 'rm -rf "$$stage"' EXIT; \
	qlzip -j -Q2 "$$stage/game.zip" "$(ENGINE)"; \
	qlzip "$$stage/game.zip" dizzy_pakfile; \
	mv "$$stage/game.zip" $@

clean:
	rm -f dizzy_gscheck dizzy_gscheck.zip
	rm -f dizzy_pak dizzy_pak.zip dizzy_map dizzy_map.zip player.o \
		$(ENGINE) dizzyage.zip dizzy_pakfile dizzy_below_qdos.zip
	rm -f .dizzy_cachetool .dizzy_gscompile
