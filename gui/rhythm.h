/* rhythm.h - finger rhythm game (Piano Tiles style) for the ncurses GUI.
 * Each finger is a lane. Pulling a finger hits the tile in that lane. */
#ifndef RHYTHM_H
#define RHYTHM_H

#include "io.h"   /* NUM_FINGERS */

/* Hooks into the host program (main.c), so the game does not depend on
 * main.c internals. Any hook may be NULL. */
typedef struct {
    /* Called every frame so vision and servos keep running during the game. */
    void (*service)(void);
    /* 1 while fresh vision frames are arriving. */
    int  (*signal_ok)(void);
    /* Latest finger curl values, 0 (open) .. 100 (closed). */
    void (*get_curl)(int curl[NUM_FINGERS]);
    /* The game opened / closed. main.c uses these to turn auto mode on so the
     * robot hand mirrors the player, and to restore it afterwards. */
    void (*enter)(void);
    void (*leave)(void);
    /* Demo mode: close (down=1) or open (down=0) one robot finger right now. */
    void (*press)(int lane, int down);
    /* Demo mode started (1) or stopped (0). While on, vision does not drive
     * the fingers and the hand starts and ends open. */
    void (*set_demo)(int on);
} RhythmHost;

/* Runs the game until the player quits. Takes over the screen and input. */
void rhythm_run(const RhythmHost *host);

#endif
