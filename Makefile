# Build the GUI from an MSYS2 MINGW64 shell:
#   pacman -S --needed mingw-w64-x86_64-gcc mingw-w64-x86_64-ncurses mingw-w64-x86_64-pkg-config make
#   make
CC      ?= gcc
CFLAGS  ?= -std=gnu99 -Wall -Wextra -O2
PKG := $(shell pkg-config --exists ncursesw 2>/dev/null && echo ncursesw || echo ncurses)
NC_CFLAGS := $(shell pkg-config --cflags $(PKG) 2>/dev/null)
NC_LIBS   := $(shell pkg-config --libs $(PKG) 2>/dev/null)
# Fallbacks if pkg-config knows nothing about ncurses (MSYS2 puts headers in include/ncurses).
ifeq ($(strip $(NC_LIBS)),)
NC_CFLAGS := -I/mingw64/include/ncurses
NC_LIBS   := -lncursesw
endif

GUI_DIR := gui
TARGET  := $(GUI_DIR)/handgui.exe

all: $(TARGET)

$(GUI_DIR)/main.o: $(GUI_DIR)/main.c $(GUI_DIR)/io.h
	$(CC) $(CFLAGS) $(NC_CFLAGS) -c $< -o $@

$(GUI_DIR)/main.o: $(GUI_DIR)/asteroids.h

$(GUI_DIR)/asteroids.o: $(GUI_DIR)/asteroids.c $(GUI_DIR)/asteroids.h $(GUI_DIR)/io.h
	$(CC) $(CFLAGS) $(NC_CFLAGS) -c $< -o $@

$(GUI_DIR)/io.o: $(GUI_DIR)/io.c $(GUI_DIR)/io.h
	$(CC) $(CFLAGS) -c $< -o $@

$(TARGET): $(GUI_DIR)/main.o $(GUI_DIR)/io.o $(GUI_DIR)/asteroids.o
	$(CC) $^ -o $@ $(NC_LIBS) -lws2_32 -lm

clean:
	rm -f $(GUI_DIR)/*.o $(TARGET)

.PHONY: all clean
