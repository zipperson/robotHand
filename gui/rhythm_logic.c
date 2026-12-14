#include <string.h>

#include "rhythm_logic.h"

#define ENDLESS_START_GAP 700
#define ENDLESS_MIN_GAP   300
#define ENDLESS_GAP_STEP  8
#define CLOCK_MAX_STEP    250   /* ignore frame hitches longer than this */

static long labs_l(long v) { return v < 0 ? -v : v; }

/* ---------- game ---------- */

void rl_init(RhythmGame *g, int lives)
{
    memset(g, 0, sizeof *g);
    g->lives = lives;
}

int rl_spawn(RhythmGame *g, int lane, long hit_ms)
{
    int i;
    if (lane < 0 || lane >= RL_LANES)
        return -1;
    for (i = 0; i < RL_MAX_TILES; i++) {
        if (g->tiles[i].state == TILE_FREE) {
            g->tiles[i].state = TILE_ACTIVE;
            g->tiles[i].lane = lane;
            g->tiles[i].hit_ms = hit_ms;
            g->tiles[i].resolved_ms = 0;
            g->tiles[i].judge = JUDGE_NONE;
            return i;
        }
    }
    return -1;
}

int rl_advance(RhythmGame *g, long now_ms)
{
    int i, missed = 0;
    for (i = 0; i < RL_MAX_TILES; i++) {
        Tile *t = &g->tiles[i];
        if (t->state == TILE_ACTIVE && now_ms - t->hit_ms > RL_GOOD_MS) {
            t->state = TILE_MISSED;
            t->resolved_ms = now_ms;
            g->misses++;
            g->combo = 0;
            missed++;
            if (g->lives > 0 && --g->lives == 0)
                g->over = 1;
        } else if ((t->state == TILE_HIT || t->state == TILE_MISSED) &&
                   now_ms - t->resolved_ms > RL_LINGER_MS) {
            t->state = TILE_FREE;
        }
    }
    return missed;
}

/* Index of the earliest still-active tile in a lane, or -1. That tile is the
 * one "in play" for the lane. */
static int earliest_active(const RhythmGame *g, int lane)
{
    int i, best = -1;
    for (i = 0; i < RL_MAX_TILES; i++) {
        if (g->tiles[i].state == TILE_ACTIVE && g->tiles[i].lane == lane &&
            (best < 0 || g->tiles[i].hit_ms < g->tiles[best].hit_ms))
            best = i;
    }
    return best;
}

Judge rl_pull(RhythmGame *g, int lane, long now_ms)
{
    int best;
    Tile *t;
    long err;
    int base, mult;

    if (g->over || lane < 0 || lane >= RL_LANES)
        return JUDGE_NONE;

    best = earliest_active(g, lane);

    if (best < 0 || labs_l(g->tiles[best].hit_ms - now_ms) > RL_GOOD_MS) {
        g->combo = 0;
        g->wrong_pulls++;
        return JUDGE_NONE;
    }

    t = &g->tiles[best];
    err = labs_l(t->hit_ms - now_ms);
    t->state = TILE_HIT;
    t->resolved_ms = now_ms;
    t->judge = err <= RL_PERFECT_MS ? JUDGE_PERFECT : JUDGE_GOOD;

    if (t->judge == JUDGE_PERFECT) { g->perfects++; base = 100; }
    else                           { g->goods++;    base = 50;  }

    g->combo++;
    if (g->combo > g->best_combo)
        g->best_combo = g->combo;
    mult = 1 + g->combo / 10;
    if (mult > 5) mult = 5;
    g->score += base * mult;
    return t->judge;
}

double rl_tile_progress(const Tile *t, long now_ms, long fall_ms)
{
    if (fall_ms <= 0)
        return 1.0;
    return 1.0 - (double)(t->hit_ms - now_ms) / (double)fall_ms;
}

double rl_accuracy(const RhythmGame *g)
{
    int judged = g->perfects + g->goods + g->misses;
    if (judged == 0)
        return 0.0;
    return (g->perfects * 100.0 + g->goods * 60.0) / judged;
}

char rl_grade(double accuracy)
{
    if (accuracy >= 95.0) return 'S';
    if (accuracy >= 85.0) return 'A';
    if (accuracy >= 70.0) return 'B';
    if (accuracy >= 50.0) return 'C';
    return 'D';
}

int rl_autoplay(RhythmGame *g, long now_ms)
{
    int lane, mask = 0;
    for (lane = 0; lane < RL_LANES; lane++) {
        int best = earliest_active(g, lane);
        if (best >= 0 && g->tiles[best].hit_ms <= now_ms &&
            rl_pull(g, lane, now_ms) != JUDGE_NONE)
            mask |= 1 << lane;
    }
    return mask;
}

int rl_servo_due(const RhythmGame *g, int lane, long now_ms, long lead_ms,
                 long last_pressed_hit, long *hit_ms)
{
    int best;
    if (lane < 0 || lane >= RL_LANES)
        return 0;
    best = earliest_active(g, lane);
    if (best < 0)
        return 0;
    if (g->tiles[best].hit_ms > now_ms + lead_ms)
        return 0;                               /* not close enough yet */
    if (g->tiles[best].hit_ms == last_pressed_hit)
        return 0;                               /* already pressed for this one */
    if (hit_ms)
        *hit_ms = g->tiles[best].hit_ms;
    return 1;
}

/* ---------- pull detection ---------- */

void rl_detector_init(PullDetector *d)
{
    /* Start disarmed: a finger that is already curled must open first. */
    memset(d, 0, sizeof *d);
}

int rl_detector_update(PullDetector *d, const int curl[RL_LANES])
{
    int i, mask = 0;
    for (i = 0; i < RL_LANES; i++) {
        if (curl[i] >= RL_PULL_HIGH && d->armed[i]) {
            d->armed[i] = 0;
            mask |= 1 << i;
        } else if (curl[i] <= RL_PULL_LOW) {
            d->armed[i] = 1;
        }
    }
    return mask;
}

/* ---------- vision signal watch ---------- */

void rl_signal_init(SignalWatch *w)
{
    w->seen = 0;
    w->lost = 0;
}

int rl_signal_update(SignalWatch *w, int signal_ok, int *regained)
{
    if (regained)
        *regained = 0;
    if (signal_ok) {
        w->seen = 1;
        if (w->lost) {
            w->lost = 0;
            if (regained)
                *regained = 1;
        }
    } else if (w->seen) {
        w->lost = 1;
    }
    return w->lost;
}

/* ---------- clock ---------- */

void rl_clock_init(RlClock *c, unsigned long long real_ms, long start_game_ms)
{
    c->game_ms = start_game_ms;
    c->last_real = real_ms;
    c->paused = 0;
}

long rl_clock_tick(RlClock *c, unsigned long long real_ms)
{
    unsigned long long delta = real_ms - c->last_real;
    c->last_real = real_ms;
    if (!c->paused) {
        if (delta > CLOCK_MAX_STEP)
            delta = CLOCK_MAX_STEP;
        c->game_ms += (long)delta;
    }
    return c->game_ms;
}

void rl_clock_set_paused(RlClock *c, int paused)
{
    c->paused = paused;
}

/* ---------- endless generator ---------- */

static uint32_t next_rand(uint32_t *s)
{
    *s = *s * 1664525u + 1013904223u;
    return *s >> 8;
}

void rl_endless_init(EndlessGen *e, long first_hit_ms, uint32_t seed)
{
    e->next_hit_ms = first_hit_ms;
    e->gap_ms = ENDLESS_START_GAP;
    e->last_lane = -1;
    e->seed = seed ? seed : 1u;
}

int rl_endless_fill(RhythmGame *g, EndlessGen *e, long horizon_ms)
{
    int count = 0;
    while (e->next_hit_ms <= horizon_ms) {
        int lane = (int)(next_rand(&e->seed) % RL_LANES);
        if (lane == e->last_lane)       /* never the same lane twice in a row */
            lane = (lane + 1 + (int)(next_rand(&e->seed) % (RL_LANES - 1))) % RL_LANES;
        if (rl_spawn(g, lane, e->next_hit_ms) < 0)
            break;                      /* table full, try again next frame */
        e->last_lane = lane;
        e->next_hit_ms += e->gap_ms;
        if (e->gap_ms > ENDLESS_MIN_GAP)
            e->gap_ms -= ENDLESS_GAP_STEP;
        count++;
    }
    return count;
}
