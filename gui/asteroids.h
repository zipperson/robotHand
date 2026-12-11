/* asteroids.h - Atari-style Asteroids for the ncurses terminal. */
#ifndef ASTEROIDS_H
#define ASTEROIDS_H

/* Runs the game until the player quits (Q). Takes over the screen and input.
 * background (may be NULL) is called once per frame so the caller can keep
 * servicing vision and servos while the game is open. */
void asteroids_run(void (*background)(void));

#endif
