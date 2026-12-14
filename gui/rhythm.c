/* rhythm.c - finger rhythm game: menu, screen, input loop and play sessions.
 *
 * Game rules live in rhythm_logic.c and song data in songs.c. This file only
 * draws, reads input and keeps time.
 */
#include <ncurses.h>
#include <stdio.h>
#include <string.h>

#include "rhythm.h"
#include "rhythm_logic.h"
#include "songs.h"
#include "io.h"

#define FRAME_MS      33
#define FALL_MS       1800    /* time for a tile to fall from top to hit line */
#define LEAD_IN_MS    2500    /* first tile arrives this long after start */
#define TILE_ROWS     3
#define FEEDBACK_MS   600
#define FLASH_MS      120
#define ENDLESS_LIVES 3
#define MAX_MENU      8
#define SERVO_LEAD_MS 120     /* demo: start closing a finger this early */
#define PRESS_MS      160     /* demo: how long a finger stays closed */

/* color pairs (main.c uses 1-5) */
#define CP_LANE0     6        /* 6..10: one color per lane */
#define CP_PERFECT   11
#define CP_GOOD      12
#define CP_MISS      13
#define CP_GHOST     14

static const char *LANE_NAMES[RL_LANES] = { "THUMB", "INDEX", "MIDDLE", "RING", "PINKY" };

/* MODE_DEMO plays a song by itself and moves the robot's fingers. */
typedef enum { MODE_ENDLESS, MODE_SONG, MODE_DEMO } Mode;

/* Best score per menu item, kept until the program closes. */
static int high_score[MAX_MENU];

typedef struct {
    char label[48];
    Mode mode;
    int  song;      /* index for songs_get(), unused for endless */
} MenuItem;

typedef struct {
    int rows, cols;
    int lw;          /* lane width */
    int x0;          /* left edge of lane 0 */
    int top;         /* first field row */
    int hit_row;     /* row of the hit line */
    int bottom;      /* last field row */
} Layout;

typedef struct {
    Mode               mode;
    const Song        *song;
    RhythmGame         g;
    EndlessGen         gen;
    SongPlayer         sp;
    RlClock            clock;
    int                finished;       /* song ran to the end */
    int                best_before;    /* high score when this run started */
    int                paused;         /* player pressed P */
    int                signal_paused;  /* vision feed lost */
    PullDetector       det;
    SignalWatch        watch;
    const char        *fb_text;
    int                fb_pair;
    unsigned long long fb_until;
    unsigned long long flash_until[RL_LANES];
    long               pressed_hit[RL_LANES];  /* demo: tile each finger last pressed for */
    unsigned long long release_at[RL_LANES];   /* demo: when to open the finger again (0 = not pressed) */
} Session;

/* ---------- layout and drawing helpers ---------- */

static int compute_layout(Layout *L)
{
    getmaxyx(stdscr, L->rows, L->cols);
    L->lw = (L->cols - 2) / RL_LANES;
    if (L->lw > 12) L->lw = 12;
    if (L->lw < 6 || L->rows < 12)
        return 0;
    L->x0 = (L->cols - L->lw * RL_LANES) / 2;
    L->top = 3;
    L->bottom = L->rows - 3;
    L->hit_row = L->bottom - 1;
    return 1;
}

static void center_text(int row, int cols, const char *s, int attr)
{
    int col = (cols - (int)strlen(s)) / 2;
    if (col < 0) col = 0;
    attron(attr);
    mvprintw(row, col, "%s", s);
    attroff(attr);
}

static void fill_cell(const Layout *L, int row, int lane, int attr, const char *label)
{
    int x = L->x0 + lane * L->lw + 1, w = L->lw - 1;
    if (row < L->top || row > L->bottom)
        return;
    attron(attr);
    mvhline(row, x, ' ', w);
    if (label) {
        int len = (int)strlen(label);
        if (len > w) len = w;
        mvprintw(row, x + (w - len) / 2, "%.*s", len, label);
    }
    attroff(attr);
}

static void draw_tile(const Layout *L, const Tile *t, long now)
{
    double p = rl_tile_progress(t, now, FALL_MS);
    int cy = L->top + (int)(p * (L->hit_row - L->top) + 0.5);
    int r;

    if (t->state == TILE_HIT) {
        int pair = t->judge == JUDGE_PERFECT ? CP_PERFECT : CP_GOOD;
        for (r = L->hit_row - 1; r <= L->hit_row + 1; r++)
            fill_cell(L, r, t->lane, COLOR_PAIR(pair) | A_BOLD,
                      r == L->hit_row ? (t->judge == JUDGE_PERFECT ? "PERFECT" : "GOOD") : NULL);
        return;
    }
    if (cy - TILE_ROWS / 2 > L->bottom || cy + TILE_ROWS / 2 < L->top)
        return;
    for (r = cy - TILE_ROWS / 2; r <= cy + TILE_ROWS / 2; r++) {
        int attr = t->state == TILE_MISSED ? (COLOR_PAIR(CP_GHOST) | A_DIM)
                                           : COLOR_PAIR(CP_LANE0 + t->lane);
        fill_cell(L, r, t->lane, attr, NULL);
    }
}

static void draw_session(const Layout *L, const Session *s, long now,
                         unsigned long long real)
{
    const RhythmGame *g = &s->g;
    int i, lane, mult;
    char buf[80], title[64];

    erase();

    /* HUD */
    mult = 1 + g->combo / 10;
    if (mult > 5) mult = 5;
    if (s->mode == MODE_ENDLESS)
        snprintf(title, sizeof title, "ENDLESS");
    else
        snprintf(title, sizeof title, "%s%.40s", s->mode == MODE_DEMO ? "DEMO: " : "",
                 s->song->name);
    mvprintw(0, 1, "%s   SCORE %06d   COMBO %d (x%d)   BEST %d",
             title, g->score, g->combo, mult, g->best_combo);
    if (g->lives >= 0) {
        mvprintw(1, 1, "LIVES ");
        for (i = 0; i < g->lives; i++)
            addch('#');
    } else {
        int judged = g->perfects + g->goods + g->misses;
        int total = s->song ? s->song->count : 1;
        int pct = total ? judged * 100 / total : 0;
        mvprintw(1, 1, "ACCURACY %.0f%%   PROGRESS %d%%", rl_accuracy(g), pct);
    }
    if (s->fb_text && real < s->fb_until)
        center_text(2, L->cols, s->fb_text, COLOR_PAIR(s->fb_pair) | A_BOLD);

    /* lane separators and hit line */
    for (lane = 0; lane <= RL_LANES; lane++)
        mvvline(L->top, L->x0 + lane * L->lw, '|', L->bottom - L->top + 1);
    mvhline(L->hit_row, L->x0, '=', L->lw * RL_LANES + 1);

    /* lane flash when a finger is pulled */
    for (lane = 0; lane < RL_LANES; lane++)
        if (real < s->flash_until[lane])
            fill_cell(L, L->hit_row, lane, A_REVERSE, NULL);

    for (i = 0; i < RL_MAX_TILES; i++)
        if (g->tiles[i].state != TILE_FREE)
            draw_tile(L, &g->tiles[i], now);

    /* lane labels */
    for (lane = 0; lane < RL_LANES; lane++) {
        int w = L->lw - 1, len;
        snprintf(buf, sizeof buf, "%d %s", lane + 1, LANE_NAMES[lane]);
        len = (int)strlen(buf);
        if (len > w) len = w;
        attron(COLOR_PAIR(CP_LANE0 + lane) | A_BOLD);
        mvprintw(L->rows - 2, L->x0 + lane * L->lw + 1 + (w - len) / 2, "%.*s", len, buf);
        attroff(COLOR_PAIR(CP_LANE0 + lane) | A_BOLD);
    }
    mvprintw(L->rows - 1, 1, s->mode == MODE_DEMO
             ? "The robot hand is playing | P pause | Q menu"
             : "1-5 or pull fingers to hit | P pause | Q menu");

    if (g->over || s->finished) {
        double acc = rl_accuracy(g);
        center_text(L->rows / 2 - 2, L->cols,
                    g->over ? " G A M E   O V E R " : " SONG COMPLETE ", A_BOLD | A_REVERSE);
        snprintf(buf, sizeof buf, "Score %d   Best combo %d%s", g->score, g->best_combo,
                 s->mode != MODE_DEMO && g->score > s->best_before ? "   NEW BEST!" : "");
        center_text(L->rows / 2, L->cols, buf, A_BOLD);
        snprintf(buf, sizeof buf, "Accuracy %.0f%%   Grade %c", acc, rl_grade(acc));
        center_text(L->rows / 2 + 1, L->cols, buf, A_BOLD);
        snprintf(buf, sizeof buf, "Perfect %d   Good %d   Miss %d",
                 g->perfects, g->goods, g->misses);
        center_text(L->rows / 2 + 2, L->cols, buf, 0);
        center_text(L->rows / 2 + 4, L->cols, "R = play again    Q = menu", 0);
    } else if (s->signal_paused) {
        center_text(L->rows / 2, L->cols, " NO SIGNAL - show your hand to the camera ",
                    COLOR_PAIR(CP_MISS) | A_BOLD | A_REVERSE);
    } else if (s->paused) {
        center_text(L->rows / 2, L->cols, " PAUSED - P to resume ", A_BOLD | A_REVERSE);
    }
    refresh();
}

/* ---------- session logic ---------- */

static void set_feedback(Session *s, const char *text, int pair, unsigned long long real)
{
    s->fb_text = text;
    s->fb_pair = pair;
    s->fb_until = real + FEEDBACK_MS;
}

static void session_start(Session *s, unsigned long long real, Mode mode, int song_index)
{
    int i;
    memset(s, 0, sizeof *s);
    s->mode = mode;
    for (i = 0; i < RL_LANES; i++)
        s->pressed_hit[i] = -1;
    if (mode != MODE_ENDLESS) {
        s->song = songs_get(song_index);
        rl_init(&s->g, -1);                         /* songs have no lives */
        song_player_init(&s->sp, s->song, LEAD_IN_MS);
    } else {
        rl_init(&s->g, ENDLESS_LIVES);
        rl_endless_init(&s->gen, LEAD_IN_MS, (uint32_t)real | 1u);
    }
    rl_clock_init(&s->clock, real, 0);
    rl_detector_init(&s->det);
    rl_signal_init(&s->watch);
}

static int is_playing(const Session *s)
{
    return !s->paused && !s->signal_paused && !s->g.over && !s->finished;
}

/* A finger was pulled (key press or vision). */
static void register_pull(Session *s, int lane, long now, unsigned long long real)
{
    Judge j = rl_pull(&s->g, lane, now);
    s->flash_until[lane] = real + FLASH_MS;
    if (j == JUDGE_NONE) {
        set_feedback(s, "WRONG", CP_MISS, real);
        audio_play(AUDIO_MISS);
    } else {
        set_feedback(s, j == JUDGE_PERFECT ? "PERFECT" : "GOOD",
                     j == JUDGE_PERFECT ? CP_PERFECT : CP_GOOD, real);
        audio_play(lane);                 /* the lane's note plays the melody */
    }
}

static void apply_pause(Session *s)
{
    rl_clock_set_paused(&s->clock, s->paused || s->signal_paused);
}

static void set_paused(Session *s, int paused)
{
    s->paused = paused;
    apply_pause(s);
}

/* Reads finger curl from vision and turns pulls into hits. Also pauses the
 * game if a vision player loses the signal. */
static void vision_step(Session *s, const RhythmHost *host, long now,
                        unsigned long long real, int field_ok)
{
    int ok, regained, lost, lane, mask;
    int curl[RL_LANES];

    if (!host || !host->signal_ok || !host->get_curl)
        return;

    ok = host->signal_ok();
    lost = rl_signal_update(&s->watch, ok, &regained);
    if (lost != s->signal_paused) {
        s->signal_paused = lost;
        apply_pause(s);
    }
    if (regained)
        rl_detector_init(&s->det);   /* a finger held down must reopen first */

    if (!ok || !is_playing(s) || !field_ok)
        return;

    host->get_curl(curl);
    mask = rl_detector_update(&s->det, curl);
    for (lane = 0; lane < RL_LANES; lane++)
        if (mask & (1 << lane))
            register_pull(s, lane, now, real);
}

/* Demo mode, part 1: close each robot finger shortly before its tile is due,
 * then score the hit at the exact time like a perfect player would. */
static void demo_step(Session *s, const RhythmHost *host, long now,
                      unsigned long long real)
{
    int lane, mask;

    for (lane = 0; lane < RL_LANES; lane++) {
        long hit;
        if (rl_servo_due(&s->g, lane, now, SERVO_LEAD_MS, s->pressed_hit[lane], &hit)) {
            if (host && host->press)
                host->press(lane, 1);
            s->pressed_hit[lane] = hit;
            s->release_at[lane] = real + PRESS_MS;
        }
    }

    mask = rl_autoplay(&s->g, now);
    for (lane = 0; lane < RL_LANES; lane++) {
        if (mask & (1 << lane)) {
            s->flash_until[lane] = real + FLASH_MS;
            set_feedback(s, "PERFECT", CP_PERFECT, real);
            audio_play(lane);
        }
    }
}

/* Demo mode, part 2: open fingers again once their press time is over.
 * Runs every frame (even while paused) so no finger is left closed.
 * force opens every pressed finger immediately. */
static void demo_release(Session *s, const RhythmHost *host,
                         unsigned long long real, int force)
{
    int lane;
    for (lane = 0; lane < RL_LANES; lane++) {
        if (s->release_at[lane] && (force || real >= s->release_at[lane])) {
            if (host && host->press)
                host->press(lane, 0);
            s->release_at[lane] = 0;
        }
    }
}

static void init_colors(void)
{
    if (!has_colors())
        return;
    init_pair(CP_LANE0 + 0, COLOR_BLACK, COLOR_RED);
    init_pair(CP_LANE0 + 1, COLOR_BLACK, COLOR_YELLOW);
    init_pair(CP_LANE0 + 2, COLOR_BLACK, COLOR_GREEN);
    init_pair(CP_LANE0 + 3, COLOR_BLACK, COLOR_CYAN);
    init_pair(CP_LANE0 + 4, COLOR_BLACK, COLOR_MAGENTA);
    init_pair(CP_PERFECT, COLOR_WHITE, COLOR_GREEN);
    init_pair(CP_GOOD, COLOR_BLACK, COLOR_YELLOW);
    init_pair(CP_MISS, COLOR_RED, -1);
    init_pair(CP_GHOST, COLOR_WHITE, COLOR_BLACK);
}

/* Plays one session until the player goes back to the menu. */
static void play(const RhythmHost *host, const MenuItem *item, int *best)
{
    Session s;
    int running = 1;

    session_start(&s, io_millis(), item->mode, item->song);
    s.best_before = *best;
    if (item->mode != MODE_ENDLESS && !s.song)
        return;                                     /* bad chart, nothing to play */
    if (item->mode == MODE_DEMO && host && host->set_demo)
        host->set_demo(1);

    while (running) {
        unsigned long long real = io_millis(), dt;
        long now = rl_clock_tick(&s.clock, real);
        Layout L = {0};
        int ok = compute_layout(&L), ch;

        while ((ch = getch()) != ERR) {
            if (ch == 'q' || ch == 'Q') {
                running = 0;
            } else if (ch == 'p' || ch == 'P') {
                if (!s.g.over && !s.finished)
                    set_paused(&s, !s.paused);
            } else if (ch == 'r' || ch == 'R') {
                if (s.g.over || s.finished) {
                    demo_release(&s, host, real, 1);
                    session_start(&s, real, item->mode, item->song);
                    s.best_before = *best;
                }
            } else if (ch >= '1' && ch <= '5') {
                /* the robot plays the demo, so keys do nothing there */
                if (s.mode != MODE_DEMO && is_playing(&s) && ok)
                    register_pull(&s, ch - '1', now, real);
            }
        }

        if (host && host->service)
            host->service();
        if (s.mode != MODE_DEMO)
            vision_step(&s, host, now, real, ok);

        if (is_playing(&s)) {
            if (s.mode == MODE_ENDLESS)
                rl_endless_fill(&s.g, &s.gen, now + FALL_MS + 300);
            else
                song_player_fill(&s.g, &s.sp, now + FALL_MS + 300);
            if (rl_advance(&s.g, now) > 0) {
                set_feedback(&s, "MISS", CP_MISS, real);
                audio_play(AUDIO_MISS);
            }
            if (s.mode == MODE_DEMO)
                demo_step(&s, host, now, real);
            if (s.mode != MODE_ENDLESS && song_player_done(&s.g, &s.sp))
                s.finished = 1;
        } else if (s.g.over || s.finished) {
            rl_advance(&s.g, now);   /* let resolved tiles fade out */
        }
        if (s.mode == MODE_DEMO)
            demo_release(&s, host, real, 0);
        else if (s.g.score > *best)
            *best = s.g.score;               /* the robot's demo score doesn't count */

        if (ok) {
            draw_session(&L, &s, now, real);
        } else {
            erase();
            mvprintw(0, 0, "Terminal too small (need 32x12). Q to go back.");
            refresh();
            if (!s.paused)
                set_paused(&s, 1);
        }

        dt = io_millis() - real;
        if (dt < FRAME_MS)
            napms((int)(FRAME_MS - dt));
    }

    if (item->mode == MODE_DEMO) {
        demo_release(&s, host, io_millis(), 1);
        if (host && host->set_demo)
            host->set_demo(0);                      /* hand ends open */
    }
}

/* ---------- menu ---------- */

static int build_menu(MenuItem items[MAX_MENU])
{
    int n = 0, i;

    snprintf(items[n].label, sizeof items[n].label, "Endless");
    items[n].mode = MODE_ENDLESS;
    items[n].song = -1;
    n++;
    for (i = 0; i < songs_count() && n < MAX_MENU; i++) {
        const Song *song = songs_get(i);
        if (!song)
            continue;
        snprintf(items[n].label, sizeof items[n].label, "Song: %s", song->name);
        items[n].mode = MODE_SONG;
        items[n].song = i;
        n++;
    }
    for (i = 0; i < songs_count() && n < MAX_MENU; i++) {
        const Song *song = songs_get(i);
        if (!song)
            continue;
        snprintf(items[n].label, sizeof items[n].label, "Demo: robot plays %s", song->name);
        items[n].mode = MODE_DEMO;
        items[n].song = i;
        n++;
    }
    return n;
}

/* Returns the chosen item, or -1 to leave the game. */
static int run_menu(const RhythmHost *host, const MenuItem *items, int n, int *sel,
                    int sounds_loaded, const int *best)
{
    for (;;) {
        unsigned long long t0 = io_millis(), dt;
        int rows, cols, ch, i;

        while ((ch = getch()) != ERR) {
            if (ch == 'q' || ch == 'Q')
                return -1;
            if (ch == KEY_UP && *sel > 0)
                (*sel)--;
            else if (ch == KEY_DOWN && *sel < n - 1)
                (*sel)++;
            else if (ch == '\n' || ch == '\r' || ch == KEY_ENTER)
                return *sel;
            else if (ch >= '1' && ch < '1' + n)
                return *sel = ch - '1';
        }

        if (host && host->service)
            host->service();

        getmaxyx(stdscr, rows, cols);
        erase();
        center_text(rows / 2 - n - 3, cols, "F I N G E R   R H Y T H M", A_BOLD);
        center_text(rows / 2 - n - 1, cols, "Pull a finger to hit its tile", 0);
        for (i = 0; i < n; i++) {
            char line[128], score[24] = "";
            if (best[i] > 0)
                snprintf(score, sizeof score, "   (best %d)", best[i]);
            snprintf(line, sizeof line, "%s%d  %.40s%s%s", i == *sel ? "> " : "  ", i + 1,
                     items[i].label, score, i == *sel ? " <" : "  ");
            center_text(rows / 2 - n + 1 + i * 2, cols, line, i == *sel ? A_REVERSE | A_BOLD : 0);
        }
        if (sounds_loaded < AUDIO_COUNT)
            center_text(rows - 3, cols, sounds_loaded == 0
                        ? "Sound off: assets/sounds not found (run tools/gen_sounds.py)"
                        : "Some sound files are missing (run tools/gen_sounds.py)",
                        COLOR_PAIR(CP_MISS));
        center_text(rows - 2, cols, "Up/Down + Enter, or press a number | Q back to hand control", A_DIM);
        refresh();

        dt = io_millis() - t0;
        if (dt < FRAME_MS)
            napms((int)(FRAME_MS - dt));
    }
}

void rhythm_run(const RhythmHost *host)
{
    MenuItem items[MAX_MENU];
    int n, sel = 0, choice, sounds_loaded;

    wtimeout(stdscr, 0);   /* non-blocking input, the loop paces itself */
    init_colors();
    n = build_menu(items);
    sounds_loaded = audio_init();     /* missing files just mean no sound */
    if (host && host->enter)
        host->enter();

    while ((choice = run_menu(host, items, n, &sel, sounds_loaded, high_score)) >= 0) {
        flushinp();
        play(host, &items[choice], &high_score[choice]);
    }

    if (host && host->leave)
        host->leave();
    audio_close();
}
