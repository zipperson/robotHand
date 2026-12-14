/* rhythm_logic.h - game rules for the finger rhythm game.
 *
 * Pure logic: no ncurses, no Windows. All times are milliseconds on the
 * game clock, so the rules can be unit tested without a terminal.
 */
#ifndef RHYTHM_LOGIC_H
#define RHYTHM_LOGIC_H

#include <stdint.h>

#define RL_LANES       5
#define RL_MAX_TILES   64
#define RL_PERFECT_MS  50    /* |error| <= this is Perfect */
#define RL_GOOD_MS     120   /* |error| <= this is Good, later is a miss */
#define RL_LINGER_MS   250   /* how long a resolved tile stays for feedback */
#define RL_PULL_HIGH   60    /* curl % at which a finger counts as pulled */
#define RL_PULL_LOW    35    /* curl % below which it is released again */

typedef enum { TILE_FREE = 0, TILE_ACTIVE, TILE_HIT, TILE_MISSED } TileState;
typedef enum { JUDGE_NONE = 0, JUDGE_GOOD, JUDGE_PERFECT } Judge;

typedef struct {
    TileState state;
    int       lane;
    long      hit_ms;       /* when the tile should reach the hit line */
    long      resolved_ms;  /* when it was hit or missed */
    Judge     judge;
} Tile;

typedef struct {
    Tile tiles[RL_MAX_TILES];
    int  score, combo, best_combo;
    int  lives;             /* < 0 means unlimited */
    int  over;
    int  perfects, goods, misses, wrong_pulls;
} RhythmGame;

/* ---- game ---- */
void   rl_init(RhythmGame *g, int lives);
/* Adds a tile. Returns its slot, or -1 if the table is full or lane is bad. */
int    rl_spawn(RhythmGame *g, int lane, long hit_ms);
/* Marks late tiles as missed and frees old resolved ones.
 * Returns how many tiles were newly missed. */
int    rl_advance(RhythmGame *g, long now_ms);
/* The player pulled a finger. Returns how the pull was judged.
 * JUDGE_NONE means no tile was in range (counts as a wrong pull). */
Judge  rl_pull(RhythmGame *g, int lane, long now_ms);
/* Fraction of the way down: 0 at spawn, 1.0 exactly on the hit line. */
double rl_tile_progress(const Tile *t, long now_ms, long fall_ms);
double rl_accuracy(const RhythmGame *g);       /* 0..100 */
char   rl_grade(double accuracy);              /* 'S','A','B','C','D' */
/* Demo mode: pulls every lane whose next tile is due. Returns a bitmask of
 * the lanes that scored. Call rl_advance first. */
int    rl_autoplay(RhythmGame *g, long now_ms);

/* Demo mode servo timing. A real finger needs time to close, so the robot
 * must start moving lead_ms before the tile's hit time. Returns 1 when the
 * lane's next tile is due within lead_ms and the finger has not already been
 * pressed for it. The caller remembers *hit_ms and passes it back as
 * last_pressed_hit so each tile triggers exactly one press. */
int    rl_servo_due(const RhythmGame *g, int lane, long now_ms, long lead_ms,
                    long last_pressed_hit, long *hit_ms);

/* ---- pull detection from finger curl (0..100) ---- */
typedef struct { int armed[RL_LANES]; } PullDetector;
void rl_detector_init(PullDetector *d);
/* Returns a bitmask of lanes that were just pulled. A finger fires once per
 * pull and must drop below RL_PULL_LOW before it can fire again. */
int  rl_detector_update(PullDetector *d, const int curl[RL_LANES]);

/* ---- vision signal watch ----
 * Pauses the game when the camera feed drops, but only for players who are
 * actually using it: a keyboard-only player never sees a vision signal, so
 * the game never pauses for them. */
typedef struct { int seen; int lost; } SignalWatch;
void rl_signal_init(SignalWatch *w);
/* Call every frame with the current signal state. Returns 1 while the game
 * should be paused for lost signal. *regained (may be NULL) is set to 1 on
 * the single frame where the signal comes back. */
int  rl_signal_update(SignalWatch *w, int signal_ok, int *regained);

/* ---- game clock that stops while paused ---- */
typedef struct {
    long               game_ms;
    unsigned long long last_real;
    int                paused;
} RlClock;
void rl_clock_init(RlClock *c, unsigned long long real_ms, long start_game_ms);
long rl_clock_tick(RlClock *c, unsigned long long real_ms);
void rl_clock_set_paused(RlClock *c, int paused);

/* ---- endless tile generator (speeds up over time) ---- */
typedef struct {
    long     next_hit_ms;
    long     gap_ms;
    int      last_lane;
    uint32_t seed;
} EndlessGen;
void rl_endless_init(EndlessGen *e, long first_hit_ms, uint32_t seed);
/* Spawns tiles until the next one would land after horizon_ms.
 * Returns how many were spawned. */
int  rl_endless_fill(RhythmGame *g, EndlessGen *e, long horizon_ms);

#endif
