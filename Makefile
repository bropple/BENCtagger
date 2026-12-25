# BENCtagger
#
#   make            the tagger
#   make test       the core tests, which need no raylib and no window
#   make testmedia  the files the tests want (needs the ffmpeg command)
#   make icons      every icon size, from the artwork in assets/icon
#   make info       what the build decided about raylib, ffmpeg and TagLib
#   make clean      remove everything the build made
#
# The core is built without raylib on purpose, the same split BENCsnip has.
# It is what makes the tests possible, and what a folder mode or a
# command-line version would be built on.

CXX      ?= c++
CC       ?= cc
CXXFLAGS ?= -O2 -g
CXXFLAGS += -std=c++17 -Wall -Wextra -Wno-unused-parameter -MMD -MP
CFLAGS   ?= -O2 -g
CFLAGS   += -std=c99 -Wall -Wextra -MMD -MP
CPPFLAGS += -Isrc/core

.DEFAULT_GOAL := all
UNAME_S := $(shell uname -s)

ifeq ($(OS),Windows_NT)
  EXE := .exe
else
  EXE :=
endif

CORE_SRC := $(addprefix src/core/,tg_file.cpp tg_image.cpp tg_tags.cpp tg_convert.cpp tg_album.cpp tg_stb.cpp)
CORE_OBJ := $(CORE_SRC:.cpp=.o)
CORE_LIB := libbenctagger.a

GUI_SRC  := $(addprefix src/gui/,main.cpp tg_gui.cpp tg_glyphs.cpp tg_bitfont.cpp tg_filedlg.cpp)
GUI_OBJ  := $(GUI_SRC:.cpp=.o)
GUI      := benctagger$(EXE)

# NSOpenPanel is AppKit, and Objective-C++; see tg_filedlg_mac.mm.
ifeq ($(UNAME_S),Darwin)
  GUI_MM   := src/gui/tg_filedlg_mac.mm
  GUI_OBJ  += $(GUI_MM:.mm=.o)
  MAC_LIBS := -framework AppKit
endif

TEST_SRC := tests/core_test.cpp
TEST_OBJ := $(TEST_SRC:.cpp=.o)
TEST     := benctagger-test$(EXE)

# Assets live in the binary, not beside it - see src/core/tg_embed.h.
EMBED     := src/core/tg_embed.c
EMBED_OBJ := src/core/tg_embed.o
EMBED_IN  := assets/fonts/TerminusTTF-Bold.ttf assets/brand/BENCO_Logo_Terminal.png \
             $(foreach s,16 32 48 64,assets/icon/icon-$(s).png) \
             assets/fonts/OFL.txt LICENSE NOTICE

# ------------------------------------------------------------------
# raylib: vendor/raylib, then RAYLIB=/prefix, then pkg-config. Static where
# there is a libraylib.a. Same arrangement as BENCsnip.
#
# Release builds run tools/no-gamepads.sh over raylib's source first. Without
# it the program works, and on a Windows machine with a lot of peripherals its
# window takes ten seconds to open.
# ------------------------------------------------------------------
ifneq ($(wildcard vendor/raylib/lib/libraylib.a),)
  RAYLIB_DIR := vendor/raylib
else ifdef RAYLIB
  RAYLIB_DIR := $(RAYLIB)
endif

ifdef RAYLIB_DIR
  RL_FROM   := $(RAYLIB_DIR)
  RL_CFLAGS := -I$(RAYLIB_DIR)/include
  RL_STATIC := $(wildcard $(RAYLIB_DIR)/lib/libraylib.a)
  RL_LIBS   := $(if $(RL_STATIC),$(RL_STATIC),-L$(RAYLIB_DIR)/lib -lraylib)
  ifeq ($(UNAME_S),Darwin)
    RL_SYS := -framework CoreVideo -framework IOKit -framework Cocoa -framework OpenGL
  else ifeq ($(OS),Windows_NT)
    RL_SYS := -lopengl32 -lgdi32 -lwinmm
  else
    RL_SYS := -lGL -lm -lpthread -ldl -lrt -lX11
  endif
else
  RL_FROM   := pkg-config
  RL_CFLAGS := $(shell pkg-config --cflags raylib 2>/dev/null)
  RL_LIBS   := $(shell pkg-config --libs --static raylib 2>/dev/null)
endif

# ------------------------------------------------------------------
# ffmpeg and TagLib: vendor/deps, then DEPS=/prefix, then pkg-config.
# tools/build-deps.sh makes the first one, static, for release builds.
# ------------------------------------------------------------------
DEP_MODS := taglib libavformat libavcodec libswscale libswresample libavutil

ifneq ($(wildcard vendor/deps/lib/libavformat.a),)
  DEPS_DIR := $(CURDIR)/vendor/deps
else ifdef DEPS
  DEPS_DIR := $(DEPS)
endif

ifdef DEPS_DIR
  DEP_FROM := $(DEPS_DIR)
  DEP_PC   := PKG_CONFIG_PATH="$(DEPS_DIR)/lib/pkgconfig" pkg-config --static
else
  DEP_FROM := pkg-config
  DEP_PC   := pkg-config
endif

DEP_CFLAGS := $(shell $(DEP_PC) --cflags $(DEP_MODS) 2>/dev/null)
DEP_LIBS   := $(shell $(DEP_PC) --libs $(DEP_MODS) 2>/dev/null)
CPPFLAGS   += $(DEP_CFLAGS)

# TagLib's headers decorate every symbol for a DLL unless told otherwise.
ifdef DEPS_DIR
  CPPFLAGS += -DTAGLIB_STATIC
endif

# Which libraries the objects were compiled against. Changing prefixes changes
# the headers without changing a source file, and AVFrame is not the same size
# in every ffmpeg - see BENCsnip's Makefile for how that goes.
STAMP := .deps-prefix
.PHONY: FORCE
FORCE:
$(STAMP): FORCE
	@printf '%s\n' '$(DEP_FROM) | $(DEP_CFLAGS)' | cmp -s - $@ || \
	  printf '%s\n' '$(DEP_FROM) | $(DEP_CFLAGS)' > $@

# Windows: the icon as a resource, no console behind the window, and the
# compiler's own runtime inside the executable. Against MSYS2's packaged
# libraries only those stay DLLs.
ifeq ($(OS),Windows_NT)
  GUI_RES  := src/gui/benctagger.res.o
  WIN_LIBS := -lcomdlg32 -lshell32 -lole32 -luuid
  GUI_LINK := -mwindows -static -static-libgcc -static-libstdc++
  ifeq ($(DEP_FROM),pkg-config)
    DEP_LINK := -Wl,-Bdynamic $(DEP_LIBS) -Wl,-Bstatic
  endif
endif
DEP_LINK ?= $(DEP_LIBS)

# ffmpeg asks for libatomic whether or not anything in it is used, and that is
# one more library for somebody not to have.
ifeq ($(UNAME_S),Linux)
  GUI_LINK := -Wl,--as-needed
endif

.PHONY: all gui core test clean info check-deps testmedia icons
all: gui
gui: check-deps $(GUI)
core: $(CORE_LIB)

%.o: %.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(RL_CFLAGS) -c $< -o $@
%.o: %.mm
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(RL_CFLAGS) -fno-objc-arc -c $< -o $@

$(CORE_OBJ) $(GUI_OBJ) $(TEST_OBJ): $(STAMP)

# No raylib on this command line, so the core cannot start using it.
$(CORE_OBJ): %.o: %.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(CORE_LIB): $(CORE_OBJ) $(EMBED_OBJ)
	$(AR) rcs $@ $^

mkembed$(EXE): tools/mkembed.c
	$(CC) $(CFLAGS) $< -o $@

$(EMBED): mkembed$(EXE) $(EMBED_IN) Makefile
	./mkembed$(EXE) $@ \
	  TG_FONT_TTF     assets/fonts/TerminusTTF-Bold.ttf \
	  TG_LOGO_PNG     assets/brand/BENCO_Logo_Terminal.png \
	  TG_ICON_16      assets/icon/icon-16.png \
	  TG_ICON_32      assets/icon/icon-32.png \
	  TG_ICON_48      assets/icon/icon-48.png \
	  TG_ICON_64      assets/icon/icon-64.png \
	  TG_LICENSE_OFL  assets/fonts/OFL.txt \
	  TG_LICENSE_MIT  LICENSE \
	  TG_NOTICE       NOTICE

$(EMBED_OBJ): $(EMBED)
	$(CC) $(CFLAGS) -c $< -o $@

src/gui/benctagger.res.o: src/gui/benctagger.rc assets/icon/benctagger.ico
	windres $< -o $@

$(GUI): $(GUI_OBJ) $(GUI_RES) $(CORE_LIB)
	$(CXX) $(CXXFLAGS) $(GUI_LINK) $(GUI_OBJ) $(GUI_RES) $(CORE_LIB) \
	  $(RL_LIBS) $(RL_SYS) $(DEP_LINK) $(WIN_LIBS) $(MAC_LIBS) -o $@

test: $(TEST)
	./$(TEST)

$(TEST): $(TEST_OBJ) $(CORE_LIB)
	$(CXX) $(CXXFLAGS) $^ $(DEP_LIBS) -o $@

check-deps:
	@if [ -z "$(RL_LIBS)" ]; then \
	  echo "  No raylib found. Put one in vendor/raylib (include/ and lib/),"; \
	  echo "  pass RAYLIB=/prefix, or install the system package."; exit 1; fi
	@if [ -z "$(DEP_LIBS)" ]; then \
	  echo "  ffmpeg or TagLib (2.0 or later) was not found. Install them:"; \
	  echo "    pacman -S ffmpeg taglib"; \
	  echo "    brew install ffmpeg taglib"; \
	  echo "  or build static ones with tools/build-deps.sh."; exit 1; fi

info:
	@echo "  platform     = $(UNAME_S)"
	@echo "  raylib from  = $(RL_FROM)"
	@echo "  raylib libs  = $(RL_LIBS) $(RL_SYS)"
	@echo "  deps from    = $(DEP_FROM)"
	@echo "  deps cflags  = $(DEP_CFLAGS)"
	@echo "  deps libs    = $(DEP_LIBS)"

clean:
	rm -f $(CORE_OBJ) $(GUI_OBJ) $(EMBED_OBJ) $(TEST_OBJ) $(GUI_RES) $(CORE_LIB) \
	      $(GUI) $(TEST) mkembed$(EXE) $(EMBED) src/core/*.d src/gui/*.d tests/*.d $(STAMP)

-include $(CORE_SRC:.cpp=.d) $(GUI_SRC:.cpp=.d) $(TEST_SRC:.cpp=.d) $(GUI_MM:.mm=.d)

testmedia:
	tools/make-testmedia.sh

icons:
	tools/make-icons.sh
