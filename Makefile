# Build the GUI from an MSYS2 MINGW64 shell:
#   pacman -S --needed mingw-w64-x86_64-gcc mingw-w64-x86_64-ncurses mingw-w64-x86_64-pkg-config make
#   make          build gui/handgui.exe
#   make test     build and run the unit tests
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

# Files that include ncurses get NC_CFLAGS. io.c must not (it includes windows.h).
NC_OBJS := $(GUI_DIR)/main.o $(GUI_DIR)/rhythm.o
LOGIC_OBJS := $(GUI_DIR)/rhythm_logic.o $(GUI_DIR)/songs.o
OBJS    := $(NC_OBJS) $(GUI_DIR)/io.o $(LOGIC_OBJS)

all: $(TARGET)

$(NC_OBJS): $(GUI_DIR)/%.o: $(GUI_DIR)/%.c
	$(CC) $(CFLAGS) $(NC_CFLAGS) -c $< -o $@

$(GUI_DIR)/io.o: $(GUI_DIR)/io.c $(GUI_DIR)/io.h
	$(CC) $(CFLAGS) -c $< -o $@

# Pure logic: no ncurses, no Windows headers.
$(LOGIC_OBJS): $(GUI_DIR)/%.o: $(GUI_DIR)/%.c
	$(CC) $(CFLAGS) -c $< -o $@

$(GUI_DIR)/main.o:         $(GUI_DIR)/io.h $(GUI_DIR)/rhythm.h
$(GUI_DIR)/rhythm.o:       $(GUI_DIR)/io.h $(GUI_DIR)/rhythm.h $(GUI_DIR)/rhythm_logic.h $(GUI_DIR)/songs.h
$(GUI_DIR)/rhythm_logic.o: $(GUI_DIR)/rhythm_logic.h
$(GUI_DIR)/songs.o:        $(GUI_DIR)/songs.h $(GUI_DIR)/rhythm_logic.h

$(TARGET): $(OBJS)
	$(CC) $^ -o $@ $(NC_LIBS) -lws2_32 -lwinmm -lm

TEST_BIN := tests/test_rhythm.exe

$(TEST_BIN): tests/test_rhythm.c $(GUI_DIR)/rhythm_logic.c $(GUI_DIR)/rhythm_logic.h $(GUI_DIR)/songs.c $(GUI_DIR)/songs.h
	$(CC) $(CFLAGS) tests/test_rhythm.c $(GUI_DIR)/rhythm_logic.c $(GUI_DIR)/songs.c -o $@ -lm

test: $(TEST_BIN)
	./$(TEST_BIN)

# Plays every game sound once. Needs the WAV files and an audio device.
AUDIO_BIN := tests/audio_smoke.exe

$(AUDIO_BIN): tests/audio_smoke.c $(GUI_DIR)/io.c $(GUI_DIR)/io.h
	$(CC) $(CFLAGS) tests/audio_smoke.c $(GUI_DIR)/io.c -o $@ -lws2_32 -lwinmm

audio-smoke: $(AUDIO_BIN)
	./$(AUDIO_BIN)

clean:
	rm -f $(GUI_DIR)/*.o $(TARGET) $(TEST_BIN) $(AUDIO_BIN)

.PHONY: all clean test audio-smoke
