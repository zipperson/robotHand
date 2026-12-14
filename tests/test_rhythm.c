/* Unit tests for gui/rhythm_logic.c. Run with: make test */
#include <stdio.h>
#include <string.h>

#include "../gui/rhythm_logic.h"
#include "../gui/songs.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* ---- judging windows ---- */

static void test_judging_windows(void)
{
    RhythmGame g;

    rl_init(&g, 3);
    rl_spawn(&g, 2, 1000);
    CHECK(rl_pull(&g, 2, 1000) == JUDGE_PERFECT);

    rl_init(&g, 3);
    rl_spawn(&g, 2, 1000);
    CHECK(rl_pull(&g, 2, 1050) == JUDGE_PERFECT);   /* edge of Perfect */

    rl_init(&g, 3);
    rl_spawn(&g, 2, 1000);
    CHECK(rl_pull(&g, 2, 1051) == JUDGE_GOOD);

    rl_init(&g, 3);
    rl_spawn(&g, 2, 1000);
    CHECK(rl_pull(&g, 2, 900) == JUDGE_GOOD);       /* early counts too */

    rl_init(&g, 3);
    rl_spawn(&g, 2, 1000);
    CHECK(rl_pull(&g, 2, 1120) == JUDGE_GOOD);      /* edge of Good */

    rl_init(&g, 3);
    rl_spawn(&g, 2, 1000);
    CHECK(rl_pull(&g, 2, 1121) == JUDGE_NONE);
    CHECK(rl_pull(&g, 2, 879) == JUDGE_NONE);
}

/* ---- lanes are independent ---- */

static void test_lanes(void)
{
    RhythmGame g;

    rl_init(&g, 3);
    rl_spawn(&g, 1, 1000);
    CHECK(rl_pull(&g, 3, 1000) == JUDGE_NONE);      /* wrong lane */
    CHECK(g.wrong_pulls == 1);
    CHECK(g.tiles[0].state == TILE_ACTIVE);         /* tile untouched */
    CHECK(rl_pull(&g, 1, 1000) == JUDGE_PERFECT);
    CHECK(rl_pull(&g, -1, 1000) == JUDGE_NONE);     /* bad lane is safe */
    CHECK(rl_pull(&g, 5, 1000) == JUDGE_NONE);
    CHECK(rl_spawn(&g, 7, 1000) == -1);
}

static void test_earliest_tile_first(void)
{
    RhythmGame g;
    int a, b;

    rl_init(&g, 3);
    b = rl_spawn(&g, 0, 1300);
    a = rl_spawn(&g, 0, 1000);          /* spawned later but earlier in time */
    CHECK(rl_pull(&g, 0, 1010) == JUDGE_PERFECT);
    CHECK(g.tiles[a].state == TILE_HIT);
    CHECK(g.tiles[b].state == TILE_ACTIVE);
    /* Pulling when only a far-future tile remains is a wrong pull. */
    CHECK(rl_pull(&g, 0, 1020) == JUDGE_NONE);
}

/* ---- misses, lives, combo ---- */

static void test_miss_and_lives(void)
{
    RhythmGame g;

    rl_init(&g, 2);
    rl_spawn(&g, 0, 1000);
    rl_spawn(&g, 1, 1100);
    CHECK(rl_advance(&g, 1120) == 0);               /* still within Good */
    CHECK(rl_advance(&g, 1121) == 1);               /* first tile missed */
    CHECK(g.misses == 1 && g.lives == 1 && !g.over);
    CHECK(rl_advance(&g, 1221) == 1);
    CHECK(g.misses == 2 && g.lives == 0 && g.over);
    CHECK(rl_advance(&g, 1300) == 0);               /* no double counting */

    /* Once the game is over, pulls do nothing. */
    rl_spawn(&g, 2, 1400);
    CHECK(rl_pull(&g, 2, 1400) == JUDGE_NONE);
    CHECK(g.perfects == 0);
}

static void test_unlimited_lives(void)
{
    RhythmGame g;
    int i;

    rl_init(&g, -1);
    for (i = 0; i < 20; i++)
        rl_spawn(&g, i % RL_LANES, 1000 + i * 10);
    rl_advance(&g, 5000);
    CHECK(g.misses == 20);
    CHECK(!g.over);
    CHECK(g.lives == -1);
}

static void test_combo_and_score(void)
{
    RhythmGame g;
    int i;

    rl_init(&g, 3);
    for (i = 0; i < 3; i++)
        rl_spawn(&g, 0, 1000 + i * 400);
    rl_pull(&g, 0, 1000);
    rl_pull(&g, 0, 1400);
    rl_pull(&g, 0, 1800);
    CHECK(g.combo == 3 && g.best_combo == 3);
    CHECK(g.score == 300);

    /* Wrong pull resets the combo but keeps best and costs no life. */
    rl_pull(&g, 4, 2000);
    CHECK(g.combo == 0 && g.best_combo == 3);
    CHECK(g.lives == 3);

    /* A miss resets the combo too. */
    rl_spawn(&g, 0, 3000);
    rl_pull(&g, 0, 3000);
    CHECK(g.combo == 1);
    rl_spawn(&g, 1, 3100);
    rl_advance(&g, 3300);
    CHECK(g.combo == 0);

    /* Good hits are worth half. */
    rl_init(&g, 3);
    rl_spawn(&g, 0, 1000);
    rl_pull(&g, 0, 1100);
    CHECK(g.score == 50);
}

static void test_combo_multiplier(void)
{
    RhythmGame g;
    int i, before;

    rl_init(&g, -1);
    for (i = 0; i < 12; i++)
        rl_spawn(&g, i % RL_LANES, 1000 + i * 200);
    for (i = 0; i < 9; i++)
        rl_pull(&g, i % RL_LANES, 1000 + i * 200);
    CHECK(g.combo == 9);
    CHECK(g.score == 900);              /* x1 up to combo 9 */
    before = g.score;
    rl_pull(&g, 9 % RL_LANES, 1000 + 9 * 200);   /* 10th hit */
    CHECK(g.score - before == 200);     /* x2 from combo 10 */
}

/* ---- tile housekeeping ---- */

static void test_tile_lifecycle(void)
{
    RhythmGame g;
    int i, idx;

    rl_init(&g, 3);
    idx = rl_spawn(&g, 0, 1000);
    rl_pull(&g, 0, 1000);
    rl_advance(&g, 1000 + RL_LINGER_MS);
    CHECK(g.tiles[idx].state == TILE_HIT);          /* still lingering */
    rl_advance(&g, 1000 + RL_LINGER_MS + 1);
    CHECK(g.tiles[idx].state == TILE_FREE);         /* recycled */

    /* Table full returns -1, and slots come back after resolving. */
    rl_init(&g, -1);
    for (i = 0; i < RL_MAX_TILES; i++)
        CHECK(rl_spawn(&g, 0, 1000) >= 0);
    CHECK(rl_spawn(&g, 0, 1000) == -1);
    rl_advance(&g, 2000);                           /* all missed */
    rl_advance(&g, 2000 + RL_LINGER_MS + 1);        /* all freed */
    CHECK(rl_spawn(&g, 0, 5000) >= 0);
}

static void test_progress(void)
{
    Tile t;
    memset(&t, 0, sizeof t);
    t.hit_ms = 2000;
    CHECK(rl_tile_progress(&t, 2000, 1000) == 1.0);
    CHECK(rl_tile_progress(&t, 1000, 1000) == 0.0);
    CHECK(rl_tile_progress(&t, 1500, 1000) == 0.5);
    CHECK(rl_tile_progress(&t, 2100, 1000) > 1.0);  /* past the line */
}

static void test_accuracy_and_grade(void)
{
    RhythmGame g;

    rl_init(&g, -1);
    CHECK(rl_accuracy(&g) == 0.0);
    g.perfects = 10;
    CHECK(rl_accuracy(&g) == 100.0);
    CHECK(rl_grade(rl_accuracy(&g)) == 'S');
    g.perfects = 0; g.goods = 10;
    CHECK(rl_accuracy(&g) == 60.0);
    CHECK(rl_grade(60.0) == 'C');
    CHECK(rl_grade(90.0) == 'A');
    CHECK(rl_grade(75.0) == 'B');
    CHECK(rl_grade(10.0) == 'D');
    g.perfects = 5; g.goods = 0; g.misses = 5;
    CHECK(rl_accuracy(&g) == 50.0);
}

/* ---- pull detector ---- */

static void test_detector(void)
{
    PullDetector d;
    int curl[RL_LANES] = {0, 0, 0, 0, 0};

    rl_detector_init(&d);
    CHECK(rl_detector_update(&d, curl) == 0);       /* arms all fingers */

    curl[2] = 80;
    CHECK(rl_detector_update(&d, curl) == (1 << 2));/* fires once */
    CHECK(rl_detector_update(&d, curl) == 0);       /* held, no repeat */
    curl[2] = 50;                                   /* between thresholds */
    CHECK(rl_detector_update(&d, curl) == 0);
    curl[2] = 80;
    CHECK(rl_detector_update(&d, curl) == 0);       /* did not re-arm yet */
    curl[2] = 30;
    CHECK(rl_detector_update(&d, curl) == 0);       /* released */
    curl[2] = 61;
    CHECK(rl_detector_update(&d, curl) == (1 << 2));/* fires again */

    /* Threshold edges. */
    memset(curl, 0, sizeof curl);
    rl_detector_update(&d, curl);
    curl[0] = RL_PULL_HIGH - 1;
    CHECK(rl_detector_update(&d, curl) == 0);
    curl[0] = RL_PULL_HIGH;
    CHECK(rl_detector_update(&d, curl) == 1);

    /* Several fingers at once. */
    memset(curl, 0, sizeof curl);
    rl_detector_update(&d, curl);
    curl[1] = 90; curl[4] = 90;
    CHECK(rl_detector_update(&d, curl) == ((1 << 1) | (1 << 4)));
}

static void test_detector_starts_disarmed(void)
{
    PullDetector d;
    int curl[RL_LANES] = {90, 0, 0, 0, 0};

    rl_detector_init(&d);
    CHECK(rl_detector_update(&d, curl) == 0);       /* already curled: ignore */
    curl[0] = 10;
    CHECK(rl_detector_update(&d, curl) == 0);       /* opens, arms */
    curl[0] = 90;
    CHECK(rl_detector_update(&d, curl) == 1);
}

/* ---- vision signal watch ---- */

static void test_signal_watch(void)
{
    SignalWatch w;
    int regained = 5;

    rl_signal_init(&w);
    /* Keyboard-only player: no signal ever, never paused. */
    CHECK(rl_signal_update(&w, 0, &regained) == 0);
    CHECK(regained == 0);
    CHECK(rl_signal_update(&w, 0, NULL) == 0);

    /* Vision shows up: still running. */
    CHECK(rl_signal_update(&w, 1, &regained) == 0);
    CHECK(regained == 0);
    CHECK(rl_signal_update(&w, 1, &regained) == 0);

    /* Signal drops: paused and stays paused. */
    CHECK(rl_signal_update(&w, 0, &regained) == 1);
    CHECK(rl_signal_update(&w, 0, &regained) == 1);
    CHECK(regained == 0);

    /* Signal returns: resumes, with exactly one regained flag. */
    CHECK(rl_signal_update(&w, 1, &regained) == 0);
    CHECK(regained == 1);
    CHECK(rl_signal_update(&w, 1, &regained) == 0);
    CHECK(regained == 0);

    /* Drops again later. */
    CHECK(rl_signal_update(&w, 0, NULL) == 1);
}

/* ---- clock and pause ---- */

static void test_clock_pause(void)
{
    RlClock c;

    rl_clock_init(&c, 1000, 0);
    CHECK(rl_clock_tick(&c, 1033) == 33);
    CHECK(rl_clock_tick(&c, 1066) == 66);

    rl_clock_set_paused(&c, 1);
    CHECK(rl_clock_tick(&c, 2000) == 66);           /* frozen */
    CHECK(rl_clock_tick(&c, 3000) == 66);
    rl_clock_set_paused(&c, 0);
    CHECK(rl_clock_tick(&c, 3033) == 99);           /* resumes without a jump */

    /* A long frame hitch is capped. */
    CHECK(rl_clock_tick(&c, 10000) == 99 + 250);

    rl_clock_init(&c, 500, -2000);                  /* lead-in */
    CHECK(rl_clock_tick(&c, 600) == -1900);
}

/* Tiles must not reach their time while the signal is lost and the clock is
 * paused: nothing is missed and the player can still hit them afterwards. */
static void test_pause_preserves_tiles(void)
{
    RhythmGame g;
    RlClock c;
    long now;

    rl_init(&g, 3);
    rl_clock_init(&c, 0, 0);
    rl_spawn(&g, 0, 500);

    rl_clock_tick(&c, 200);
    now = rl_clock_tick(&c, 400);
    CHECK(now == 400);
    rl_advance(&g, now);
    rl_clock_set_paused(&c, 1);                     /* signal lost */
    now = rl_clock_tick(&c, 5000);
    CHECK(rl_advance(&g, now) == 0);
    CHECK(g.misses == 0 && g.lives == 3);
    rl_clock_set_paused(&c, 0);                     /* signal back */
    now = rl_clock_tick(&c, 5100);                  /* game time 500 */
    CHECK(rl_pull(&g, 0, now) == JUDGE_PERFECT);
}

/* ---- autoplay (demo mode) ---- */

static void test_autoplay_is_always_perfect(void)
{
    RhythmGame g;
    EndlessGen e;
    long now;
    int hits = 0;

    rl_init(&g, 3);
    rl_endless_init(&e, 1000, 12345u);
    for (now = 0; now < 40000; now += 33) {         /* 30 fps frames */
        rl_endless_fill(&g, &e, now + 2000);
        rl_advance(&g, now);
        hits += __builtin_popcount((unsigned)rl_autoplay(&g, now));
    }
    CHECK(hits > 50);
    CHECK(g.goods == 0);
    CHECK(g.misses == 0);
    CHECK(g.perfects == hits);
    CHECK(!g.over);
}

/* ---- songs ---- */

static void test_song_parser(void)
{
    SongNote n[16];

    CHECK(song_parse("C1 R0.5 E0.5 G2", n, 16) == 3);
    CHECK(n[0].beat == 0.0 && n[0].lane == 0);
    CHECK(n[1].beat == 1.5 && n[1].lane == 2);      /* rest advanced time */
    CHECK(n[2].beat == 2.0 && n[2].lane == 4);

    CHECK(song_parse("D F", n, 16) == 2);           /* default length is 1 */
    CHECK(n[1].beat == 1.0 && n[1].lane == 3);
    CHECK(song_parse("  C1   D1\n E1 ", n, 16) == 3);/* spacing is flexible */
    CHECK(song_parse("", n, 16) == 0);
    CHECK(song_parse("R4", n, 16) == 0);

    CHECK(song_parse("X1", n, 16) == -1);           /* unknown note */
    CHECK(song_parse("C0", n, 16) == -1);           /* zero length */
    CHECK(song_parse("C-1", n, 16) == -1);
    CHECK(song_parse("Cabc", n, 16) == -1);         /* not a number */
    CHECK(song_parse("C1x", n, 16) == -1);          /* junk after the number */
    CHECK(song_parse("c1", n, 16) == -1);           /* letters are uppercase */
    CHECK(song_parse("C1 C1 C1", n, 2) == -1);      /* more notes than room */
}

static void test_song_charts(void)
{
    int s;

    CHECK(songs_count() >= 2);
    for (s = 0; s < songs_count(); s++) {
        const Song *song = songs_get(s);
        int i, sorted = 1, lanes = 1, spaced = 1;

        CHECK(song != NULL);
        if (!song)
            continue;
        CHECK(song->count > 10);
        CHECK(song->bpm >= 40 && song->bpm <= 200);
        for (i = 0; i < song->count; i++) {
            if (song->notes[i].lane < 0 || song->notes[i].lane >= RL_LANES)
                lanes = 0;
            if (i > 0) {
                long gap = song_beat_ms(song, song->notes[i].beat) -
                           song_beat_ms(song, song->notes[i - 1].beat);
                if (gap <= 0)
                    sorted = 0;
                /* The robot's servos need time to close and reopen. */
                if (gap < 250)
                    spaced = 0;
            }
        }
        CHECK(sorted);
        CHECK(lanes);
        CHECK(spaced);
    }
    CHECK(songs_get(-1) == NULL);
    CHECK(songs_get(songs_count()) == NULL);
}

static void test_song_timing(void)
{
    const Song *s = songs_get(0);
    CHECK(s != NULL);
    CHECK(song_beat_ms(s, 0.0) == 0);
    CHECK(s->bpm == 90);                            /* Ode to Joy */
    CHECK(song_beat_ms(s, 1.0) == 667);             /* 666.67 rounds up */
    CHECK(song_beat_ms(s, 2.0) == 1333);
    CHECK(song_beat_ms(s, 0.5) == 333);
}

/* Plays each whole song with the autoplayer. Every note must be hit Perfect,
 * none missed, and the song must report that it is done. This proves the
 * chart, the spawn lead time and the tile table all work together. */
static void test_song_plays_through(void)
{
    int s;

    for (s = 0; s < songs_count(); s++) {
        const Song *song = songs_get(s);
        RhythmGame g;
        SongPlayer p;
        long now;
        int done_at = -1;

        rl_init(&g, -1);
        song_player_init(&p, song, 2500);
        CHECK(!song_player_done(&g, &p));
        for (now = 0; now < 200000; now += 33) {
            song_player_fill(&g, &p, now + 2100);
            rl_advance(&g, now);
            rl_autoplay(&g, now);
            if (song_player_done(&g, &p)) {
                done_at = (int)now;
                break;
            }
        }
        CHECK(done_at > 0);
        CHECK(g.perfects == song->count);
        CHECK(g.goods == 0 && g.misses == 0);
        CHECK(g.best_combo == song->count);
    }
}

/* If nobody plays, every note is missed and the song still ends. */
static void test_song_unplayed_ends(void)
{
    const Song *song = songs_get(1);
    RhythmGame g;
    SongPlayer p;
    long now;
    int done = 0;

    rl_init(&g, -1);
    song_player_init(&p, song, 2500);
    for (now = 0; now < 200000 && !done; now += 33) {
        song_player_fill(&g, &p, now + 2100);
        rl_advance(&g, now);
        done = song_player_done(&g, &p);
    }
    CHECK(done);
    CHECK(g.misses == song->count);
    CHECK(g.perfects == 0);
}

/* ---- demo servo timing ---- */

static void test_servo_due(void)
{
    RhythmGame g;
    long hit = -1;

    rl_init(&g, 3);
    CHECK(rl_servo_due(&g, 0, 1000, 120, -1, &hit) == 0);   /* no tiles */

    rl_spawn(&g, 0, 2000);
    CHECK(rl_servo_due(&g, 0, 1879, 120, -1, &hit) == 0);   /* too early */
    CHECK(rl_servo_due(&g, 0, 1880, 120, -1, &hit) == 1);   /* lead reached */
    CHECK(hit == 2000);
    CHECK(rl_servo_due(&g, 0, 1900, 120, 2000, &hit) == 0); /* only once per tile */
    CHECK(rl_servo_due(&g, 1, 1900, 120, -1, &hit) == 0);   /* other lane idle */
    CHECK(rl_servo_due(&g, -1, 1900, 120, -1, &hit) == 0);
    CHECK(rl_servo_due(&g, 9, 1900, 120, -1, &hit) == 0);
    CHECK(rl_servo_due(&g, 0, 1900, 120, -1, NULL) == 1);   /* NULL out is fine */

    /* Once the tile is hit, the next one in the lane takes over. */
    rl_spawn(&g, 0, 2700);
    rl_pull(&g, 0, 2000);
    CHECK(rl_servo_due(&g, 0, 2000, 120, 2000, &hit) == 0);
    CHECK(rl_servo_due(&g, 0, 2580, 120, 2000, &hit) == 1);
    CHECK(hit == 2700);
}

/* Simulate the demo: every tile must get exactly one press, at least the lead
 * time before it is hit, and never more than one finger-press per tile. */
static void test_servo_schedule(void)
{
    const Song *song = songs_get(0);
    RhythmGame g;
    SongPlayer p;
    long last[RL_LANES], now, lead = 120;
    int presses = 0, early_enough = 1, lane;
    long first_press_gap_min = 100000;

    rl_init(&g, -1);
    song_player_init(&p, song, 2500);
    for (lane = 0; lane < RL_LANES; lane++)
        last[lane] = -1;

    for (now = 0; now < 200000; now += 33) {
        song_player_fill(&g, &p, now + 2100);
        rl_advance(&g, now);
        for (lane = 0; lane < RL_LANES; lane++) {
            long hit;
            if (rl_servo_due(&g, lane, now, lead, last[lane], &hit)) {
                long ahead = hit - now;
                presses++;
                last[lane] = hit;
                if (ahead > lead)
                    early_enough = 0;           /* never press too early */
                if (ahead < first_press_gap_min)
                    first_press_gap_min = ahead;
            }
        }
        rl_autoplay(&g, now);
        if (song_player_done(&g, &p))
            break;
    }
    CHECK(presses == song->count);
    CHECK(early_enough);
    /* With 33 ms frames the press lands within one frame of the lead. */
    CHECK(first_press_gap_min >= lead - 33);
    CHECK(g.perfects == song->count && g.misses == 0);
}

/* ---- endless generator ---- */

static void test_endless_generator(void)
{
    RhythmGame g;
    EndlessGen e;
    long prev_hit = -1, prev_gap = 100000, last_hit = 0;
    int i, n, prev_lane = -1, ok_lanes = 1, ok_order = 1, no_repeat = 1;

    rl_init(&g, -1);
    rl_endless_init(&e, 1000, 7u);
    CHECK(e.gap_ms == 700);

    n = rl_endless_fill(&g, &e, 1000);              /* exactly one tile */
    CHECK(n == 1);
    CHECK(g.tiles[0].hit_ms == 1000);

    /* Fill far ahead. The table limit stops it, not the horizon. */
    n = rl_endless_fill(&g, &e, 1000000);
    CHECK(n == RL_MAX_TILES - 1);

    for (i = 0; i < RL_MAX_TILES; i++) {
        if (g.tiles[i].lane < 0 || g.tiles[i].lane >= RL_LANES)
            ok_lanes = 0;
        if (g.tiles[i].hit_ms <= prev_hit)
            ok_order = 0;
        if (g.tiles[i].lane == prev_lane)
            no_repeat = 0;
        if (prev_hit >= 0) {
            long gap = g.tiles[i].hit_ms - prev_hit;
            if (gap > prev_gap)
                ok_order = 0;                       /* gaps never grow */
            prev_gap = gap;
        }
        prev_hit = g.tiles[i].hit_ms;
        prev_lane = g.tiles[i].lane;
        last_hit = g.tiles[i].hit_ms;
    }
    CHECK(ok_lanes);
    CHECK(ok_order);
    CHECK(no_repeat);
    CHECK(last_hit > 1000);

    /* Speed ramp bottoms out at the minimum gap. */
    rl_init(&g, -1);
    rl_endless_init(&e, 0, 99u);
    for (i = 0; i < 200; i++) {
        rl_endless_fill(&g, &e, e.next_hit_ms);
        rl_init(&g, -1);
    }
    CHECK(e.gap_ms == 300);

    /* Same seed, same sequence. */
    {
        RhythmGame g2;
        EndlessGen e2;
        rl_init(&g, -1); rl_init(&g2, -1);
        rl_endless_init(&e, 0, 5u); rl_endless_init(&e2, 0, 5u);
        rl_endless_fill(&g, &e, 5000); rl_endless_fill(&g2, &e2, 5000);
        CHECK(memcmp(g.tiles, g2.tiles, sizeof g.tiles) == 0);
    }
}

int main(void)
{
    test_judging_windows();
    test_lanes();
    test_earliest_tile_first();
    test_miss_and_lives();
    test_unlimited_lives();
    test_combo_and_score();
    test_combo_multiplier();
    test_tile_lifecycle();
    test_progress();
    test_accuracy_and_grade();
    test_detector();
    test_detector_starts_disarmed();
    test_song_parser();
    test_song_charts();
    test_song_timing();
    test_song_plays_through();
    test_song_unplayed_ends();
    test_servo_due();
    test_servo_schedule();
    test_signal_watch();
    test_clock_pause();
    test_pause_preserves_tiles();
    test_autoplay_is_always_perfect();
    test_endless_generator();

    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
