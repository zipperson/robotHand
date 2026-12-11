/* asteroids.c - Atari-style Asteroids in ncurses.
 *
 * World units are isotropic: one terminal column = 1 unit, one terminal row = 2 units,
 * so rotation and motion look right despite tall character cells.
 *
 * Features: inertia, screen wrap, 3 asteroid sizes that split, saucers (large and
 * small, aimed shots), hyperspace, lives, extra life every 10000, levels, pause.
 */
#include <ncurses.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asteroids.h"
#include "io.h"

#define PI          3.14159265358979323846
#define FRAME_MS    33
#define MAX_AST     48
#define MAX_SHOTS   4
#define MAX_USHOTS  3
#define MAX_DEBRIS  96
#define AST_VERTS   10
#define START_LIVES 3

#define CP_SHIP   6
#define CP_AST    7
#define CP_UFO    8
#define CP_SHOT   9

/* index = size: 1 small, 2 medium, 3 large */
static const double AST_RADIUS[4] = { 0.0, 1.8, 3.6, 6.5 };
static const double AST_SPEED[4]  = { 0.0, 1.9, 1.4, 1.0 };
static const int    AST_SCORE[4]  = { 0, 100, 50, 20 };

typedef struct {
    int alive, size;
    double x, y, vx, vy, a, spin;
    double r[AST_VERTS];
} Asteroid;

typedef struct {
    int alive, respawn, invuln, thrust_t, rot_t, rot_dir, cooldown, thrusting;
    double x, y, vx, vy, ang;
} Ship;

typedef struct { double x, y, vx, vy; int life; } Shot;

typedef struct {
    int active, small, shoot, turn;
    double x, y, vx, vy;
} Ufo;

typedef struct {
    Ship ship;
    Asteroid ast[MAX_AST];
    Shot shots[MAX_SHOTS];
    Shot ushots[MAX_USHOTS];
    Shot debris[MAX_DEBRIS];
    Ufo ufo;
    int score, lives, level, next_life, ufo_timer, level_t;
    int over, paused;
    unsigned long frame;
} Game;

static double W = 80, H = 46;   /* world size, updated every frame */
static int scr_rows = 24, scr_cols = 80;
static int hi_score = 0;

/* ---------- helpers ---------- */

static double rnd(void) { return (double)rand() / (double)RAND_MAX; }

static void wrap(double *x, double *y)
{
    *x = fmod(*x, W); if (*x < 0) *x += W;
    *y = fmod(*y, H); if (*y < 0) *y += H;
}

/* Shortest signed difference a - b on a wrapping axis. */
static double wd(double a, double b, double span)
{
    double d = a - b;
    if (d > span / 2)       d -= span;
    else if (d < -span / 2) d += span;
    return d;
}

static int hit(double x1, double y1, double x2, double y2, double r)
{
    double dx = wd(x1, x2, W), dy = wd(y1, y2, H);
    return dx * dx + dy * dy <= r * r;
}

static void plot(double x, double y, int ch, int attr)
{
    int col, row;
    x = fmod(x, W); if (x < 0) x += W;
    y = fmod(y, H); if (y < 0) y += H;
    col = (int)x;
    row = (int)(y / 2.0) + 1;       /* row 0 is the HUD */
    if (col >= 0 && col < scr_cols && row >= 1 && row < scr_rows)
        mvaddch(row, col, (chtype)ch | (chtype)attr);
}

static void line(double x1, double y1, double x2, double y2, int ch, int attr)
{
    double dx = x2 - x1, dy = y2 - y1;
    int i, n = (int)(sqrt(dx * dx + dy * dy) * 2.0) + 1;
    for (i = 0; i <= n; i++)
        plot(x1 + dx * i / n, y1 + dy * i / n, ch, attr);
}

static void add_score(Game *g, int pts)
{
    g->score += pts;
    if (g->score >= g->next_life) {
        g->lives++;
        g->next_life += 10000;
    }
    if (g->score > hi_score)
        hi_score = g->score;
}

static void burst(Game *g, double x, double y, int n, double speed)
{
    int i, k = 0;
    for (i = 0; i < MAX_DEBRIS && k < n; i++) {
        if (g->debris[i].life <= 0) {
            double a = rnd() * 2 * PI, s = rnd() * speed;
            g->debris[i].x = x; g->debris[i].y = y;
            g->debris[i].vx = cos(a) * s; g->debris[i].vy = sin(a) * s;
            g->debris[i].life = 10 + rand() % 20;
            k++;
        }
    }
}

/* ---------- asteroids ---------- */

static void add_ast(Game *g, int size, double x, double y, double vx, double vy)
{
    int i, j;
    for (i = 0; i < MAX_AST; i++) {
        Asteroid *a = &g->ast[i];
        if (a->alive)
            continue;
        a->alive = 1; a->size = size;
        a->x = x; a->y = y; a->vx = vx; a->vy = vy;
        a->a = rnd() * 2 * PI;
        a->spin = (rnd() - 0.5) * 0.08;
        for (j = 0; j < AST_VERTS; j++)
            a->r[j] = 0.65 + 0.35 * rnd();
        return;
    }
}

static void rand_vel(int size, double mul, double *vx, double *vy)
{
    double sp = (0.18 + 0.28 * rnd()) * AST_SPEED[size] * mul;
    double a = rnd() * 2 * PI;
    *vx = cos(a) * sp;
    *vy = sin(a) * sp;
}

static void init_level(Game *g)
{
    int i, n = 3 + g->level;
    double mul = 1.0 + 0.08 * (g->level - 1);
    if (n > 10) n = 10;
    if (mul > 2.0) mul = 2.0;
    for (i = 0; i < n; i++) {
        double x, y, vx, vy;
        int tries = 0;
        do {
            x = rnd() * W; y = rnd() * H;
            tries++;
        } while (tries < 50 && hit(x, y, W / 2, H / 2, 20.0));
        rand_vel(3, mul, &vx, &vy);
        add_ast(g, 3, x, y, vx, vy);
    }
    g->ufo_timer = 400 + rand() % 400;
}

static void destroy_ast(Game *g, int i)
{
    Asteroid a = g->ast[i];
    g->ast[i].alive = 0;
    add_score(g, AST_SCORE[a.size]);
    burst(g, a.x, a.y, 5 + a.size * 3, 0.8);
    if (a.size > 1) {
        int k;
        double mul = 1.0 + 0.08 * (g->level - 1);
        for (k = 0; k < 2; k++) {
            double vx, vy;
            rand_vel(a.size - 1, mul, &vx, &vy);
            add_ast(g, a.size - 1, a.x, a.y, vx + a.vx * 0.5, vy + a.vy * 0.5);
        }
    }
}

/* ---------- ship ---------- */

static void kill_ship(Game *g)
{
    Ship *s = &g->ship;
    burst(g, s->x, s->y, 24, 1.2);
    s->alive = 0;
    s->thrusting = 0;
    s->respawn = 80;
    g->lives--;
    if (g->lives <= 0) {
        g->over = 1;
        if (g->score > hi_score)
            hi_score = g->score;
    }
}

static int center_clear(Game *g)
{
    int i;
    for (i = 0; i < MAX_AST; i++)
        if (g->ast[i].alive && hit(g->ast[i].x, g->ast[i].y, W / 2, H / 2, AST_RADIUS[g->ast[i].size] + 12.0))
            return 0;
    if (g->ufo.active && hit(g->ufo.x, g->ufo.y, W / 2, H / 2, 15.0))
        return 0;
    return 1;
}

static void spawn_ship(Game *g)
{
    Ship *s = &g->ship;
    s->alive = 1;
    s->x = W / 2; s->y = H / 2;
    s->vx = s->vy = 0;
    s->ang = 0;
    s->invuln = 100;
    s->thrust_t = s->rot_t = s->cooldown = 0;
}

static void fire(Game *g)
{
    Ship *s = &g->ship;
    int i;
    if (!s->alive || s->cooldown > 0)
        return;
    for (i = 0; i < MAX_SHOTS; i++) {
        if (g->shots[i].life <= 0) {
            g->shots[i].x = s->x + sin(s->ang) * 3.5;
            g->shots[i].y = s->y - cos(s->ang) * 3.5;
            g->shots[i].vx = s->vx + sin(s->ang) * 2.4;
            g->shots[i].vy = s->vy - cos(s->ang) * 2.4;
            g->shots[i].life = 34;
            s->cooldown = 5;
            return;
        }
    }
}

static void hyperspace(Game *g)
{
    Ship *s = &g->ship;
    if (!s->alive)
        return;
    s->x = rnd() * W; s->y = rnd() * H;
    s->vx = s->vy = 0;
    s->invuln = 0;
    if (rand() % 8 == 0)
        kill_ship(g);     /* the classic risk */
}

/* ---------- saucer ---------- */

static void ufo_fire(Game *g)
{
    Ufo *u = &g->ufo;
    int i;
    double ang;
    for (i = 0; i < MAX_USHOTS; i++) {
        if (g->ushots[i].life > 0)
            continue;
        if (u->small && g->ship.alive) {
            ang = atan2(wd(g->ship.y, u->y, H), wd(g->ship.x, u->x, W)) + (rnd() - 0.5) * 0.35;
        } else {
            ang = rnd() * 2 * PI;
        }
        g->ushots[i].x = u->x; g->ushots[i].y = u->y;
        g->ushots[i].vx = cos(ang) * 1.1;
        g->ushots[i].vy = sin(ang) * 1.1;
        g->ushots[i].life = 60;
        return;
    }
}

static void spawn_ufo(Game *g)
{
    Ufo *u = &g->ufo;
    int from_left = rand() % 2;
    u->active = 1;
    u->small = (rand() % 100) < (g->score > 10000 ? 70 : 25);
    u->x = from_left ? -3.0 : W + 3.0;
    u->y = rnd() * H;
    u->vx = (from_left ? 1 : -1) * (u->small ? 0.5 : 0.35);
    u->vy = 0;
    u->turn = 30 + rand() % 40;
    u->shoot = 40;
}

static void kill_ufo(Game *g, int award)
{
    Ufo *u = &g->ufo;
    burst(g, u->x, u->y, 16, 1.0);
    if (award)
        add_score(g, u->small ? 1000 : 200);
    u->active = 0;
    g->ufo_timer = 500 + rand() % 500;
}

/* ---------- game flow ---------- */

static void game_init(Game *g)
{
    memset(g, 0, sizeof *g);
    g->lives = START_LIVES;
    g->level = 1;
    g->next_life = 10000;
    spawn_ship(g);
    init_level(g);
}

static void update(Game *g)
{
    Ship *s = &g->ship;
    Ufo *u = &g->ufo;
    int i, j, n_ast = 0;

    g->frame++;

    /* ship */
    s->thrusting = 0;
    if (s->alive) {
        double sp;
        if (s->rot_t > 0) { s->ang += s->rot_dir * 0.13; s->rot_t--; }
        if (s->thrust_t > 0) {
            s->vx += sin(s->ang) * 0.07;
            s->vy -= cos(s->ang) * 0.07;
            s->thrust_t--;
            s->thrusting = 1;
        }
        sp = sqrt(s->vx * s->vx + s->vy * s->vy);
        if (sp > 2.2) { s->vx *= 2.2 / sp; s->vy *= 2.2 / sp; }
        s->vx *= 0.995; s->vy *= 0.995;
        s->x += s->vx; s->y += s->vy;
        wrap(&s->x, &s->y);
        if (s->cooldown > 0) s->cooldown--;
        if (s->invuln > 0) s->invuln--;
    } else if (!g->over) {
        if (s->respawn > 0) s->respawn--;
        if (s->respawn == 0 && center_clear(g))
            spawn_ship(g);
    }

    /* shots */
    for (i = 0; i < MAX_SHOTS; i++) {
        if (g->shots[i].life > 0) {
            g->shots[i].x += g->shots[i].vx; g->shots[i].y += g->shots[i].vy;
            wrap(&g->shots[i].x, &g->shots[i].y);
            g->shots[i].life--;
        }
    }
    for (i = 0; i < MAX_USHOTS; i++) {
        if (g->ushots[i].life > 0) {
            g->ushots[i].x += g->ushots[i].vx; g->ushots[i].y += g->ushots[i].vy;
            wrap(&g->ushots[i].x, &g->ushots[i].y);
            g->ushots[i].life--;
        }
    }
    for (i = 0; i < MAX_DEBRIS; i++) {
        if (g->debris[i].life > 0) {
            g->debris[i].x += g->debris[i].vx; g->debris[i].y += g->debris[i].vy;
            g->debris[i].life--;
        }
    }

    /* asteroids */
    for (i = 0; i < MAX_AST; i++) {
        Asteroid *a = &g->ast[i];
        if (!a->alive)
            continue;
        a->x += a->vx; a->y += a->vy; a->a += a->spin;
        wrap(&a->x, &a->y);
        n_ast++;
    }

    /* saucer */
    if (u->active) {
        u->x += u->vx; u->y += u->vy;
        u->y = fmod(u->y + H, H);
        if (--u->turn <= 0) {
            u->vy = (rand() % 3 - 1) * 0.3;
            u->turn = 30 + rand() % 40;
        }
        if (u->x < -5.0 || u->x > W + 5.0) {
            u->active = 0;
            g->ufo_timer = 500 + rand() % 500;
        } else if (--u->shoot <= 0) {
            u->shoot = u->small ? 45 : 70;
            ufo_fire(g);
        }
    } else if (n_ast > 0 && !g->over && --g->ufo_timer <= 0) {
        spawn_ufo(g);
    }

    /* player shots hit asteroids and saucer */
    for (i = 0; i < MAX_SHOTS; i++) {
        if (g->shots[i].life <= 0)
            continue;
        for (j = 0; j < MAX_AST; j++) {
            if (g->ast[j].alive &&
                hit(g->shots[i].x, g->shots[i].y, g->ast[j].x, g->ast[j].y,
                    AST_RADIUS[g->ast[j].size] * 0.9 + 0.4)) {
                destroy_ast(g, j);
                g->shots[i].life = 0;
                break;
            }
        }
        if (g->shots[i].life > 0 && u->active &&
            hit(g->shots[i].x, g->shots[i].y, u->x, u->y, u->small ? 2.2 : 3.4)) {
            kill_ufo(g, 1);
            g->shots[i].life = 0;
        }
    }

    /* ship collisions */
    if (s->alive && s->invuln == 0) {
        for (j = 0; j < MAX_AST; j++) {
            if (g->ast[j].alive &&
                hit(s->x, s->y, g->ast[j].x, g->ast[j].y, AST_RADIUS[g->ast[j].size] * 0.9 + 1.6)) {
                destroy_ast(g, j);
                kill_ship(g);
                break;
            }
        }
    }
    if (s->alive && s->invuln == 0 && u->active &&
        hit(s->x, s->y, u->x, u->y, (u->small ? 2.2 : 3.4) + 1.6)) {
        kill_ufo(g, 0);
        kill_ship(g);
    }
    for (i = 0; i < MAX_USHOTS; i++) {
        if (s->alive && s->invuln == 0 && g->ushots[i].life > 0 &&
            hit(s->x, s->y, g->ushots[i].x, g->ushots[i].y, 1.8)) {
            g->ushots[i].life = 0;
            kill_ship(g);
        }
    }

    /* next level */
    n_ast = 0;
    for (i = 0; i < MAX_AST; i++)
        if (g->ast[i].alive)
            n_ast++;
    if (n_ast == 0 && !u->active && !g->over) {
        if (++g->level_t >= 60) {
            g->level++;
            g->level_t = 0;
            init_level(g);
        }
    } else {
        g->level_t = 0;
    }
}

/* ---------- drawing ---------- */

static void draw_ship(const Ship *s)
{
    double S = 3.5, d = S * 0.9;
    double nx = s->x + sin(s->ang) * S,            ny = s->y - cos(s->ang) * S;
    double lx = s->x + sin(s->ang + 2.5) * d,      ly = s->y - cos(s->ang + 2.5) * d;
    double rx = s->x + sin(s->ang - 2.5) * d,      ry = s->y - cos(s->ang - 2.5) * d;
    int at = COLOR_PAIR(CP_SHIP) | A_BOLD;

    line(nx, ny, lx, ly, '*', at);
    line(nx, ny, rx, ry, '*', at);
    line(lx, ly, rx, ry, '*', at);
    if (s->thrusting) {
        double fx = s->x - sin(s->ang) * (S + 1.5), fy = s->y + cos(s->ang) * (S + 1.5);
        line((lx + rx) / 2, (ly + ry) / 2, fx, fy, '.', COLOR_PAIR(CP_UFO) | A_BOLD);
    }
}

static void draw_asteroid(const Asteroid *a)
{
    int i, at = COLOR_PAIR(CP_AST);
    double base = AST_RADIUS[a->size];
    double px = 0, py = 0, fx = 0, fy = 0;
    for (i = 0; i < AST_VERTS; i++) {
        double ang = a->a + 2 * PI * i / AST_VERTS;
        double x = a->x + cos(ang) * base * a->r[i];
        double y = a->y + sin(ang) * base * a->r[i];
        if (i == 0) { fx = x; fy = y; }
        else line(px, py, x, y, '#', at);
        px = x; py = y;
    }
    line(px, py, fx, fy, '#', at);
}

static void draw_ufo(const Ufo *u)
{
    double k = u->small ? 0.6 : 1.0;
    int at = COLOR_PAIR(CP_UFO) | A_BOLD;
    line(u->x - 3 * k, u->y,           u->x - 1.5 * k, u->y - 1.5 * k, 'o', at);
    line(u->x - 1.5 * k, u->y - 1.5 * k, u->x + 1.5 * k, u->y - 1.5 * k, 'o', at);
    line(u->x + 1.5 * k, u->y - 1.5 * k, u->x + 3 * k, u->y,           'o', at);
    line(u->x + 3 * k, u->y,           u->x + 1.5 * k, u->y + 1.5 * k, 'o', at);
    line(u->x + 1.5 * k, u->y + 1.5 * k, u->x - 1.5 * k, u->y + 1.5 * k, 'o', at);
    line(u->x - 1.5 * k, u->y + 1.5 * k, u->x - 3 * k, u->y,           'o', at);
    line(u->x - 3 * k, u->y,           u->x + 3 * k, u->y,           '-', at);
}

static void center_text(int row, const char *s, int attr)
{
    int col = (scr_cols - (int)strlen(s)) / 2;
    if (col < 0) col = 0;
    attron(attr);
    mvprintw(row, col, "%s", s);
    attroff(attr);
}

static void draw(const Game *g)
{
    int i;
    char buf[96];

    erase();
    snprintf(buf, sizeof buf, "SCORE %06d   HI %06d   SHIPS %d   LEVEL %d",
             g->score, hi_score, g->lives > 0 ? g->lives : 0, g->level);
    mvprintw(0, 1, "%s", buf);
    mvprintw(0, scr_cols > 22 ? scr_cols - 22 : 0, "[P]ause  [Q] back");

    for (i = 0; i < MAX_AST; i++)
        if (g->ast[i].alive)
            draw_asteroid(&g->ast[i]);
    if (g->ufo.active)
        draw_ufo(&g->ufo);
    if (g->ship.alive && (g->ship.invuln == 0 || (g->frame / 3) % 2 == 0))
        draw_ship(&g->ship);
    for (i = 0; i < MAX_SHOTS; i++)
        if (g->shots[i].life > 0)
            plot(g->shots[i].x, g->shots[i].y, '+', COLOR_PAIR(CP_SHOT) | A_BOLD);
    for (i = 0; i < MAX_USHOTS; i++)
        if (g->ushots[i].life > 0)
            plot(g->ushots[i].x, g->ushots[i].y, '*', COLOR_PAIR(CP_UFO) | A_BOLD);
    for (i = 0; i < MAX_DEBRIS; i++)
        if (g->debris[i].life > 0)
            plot(g->debris[i].x, g->debris[i].y, g->debris[i].life > 8 ? '*' : '.', COLOR_PAIR(CP_SHOT));

    if (g->frame < 150 && !g->over)
        center_text(scr_rows - 1, "LEFT/RIGHT rotate  UP thrust  SPACE fire  H hyperspace  P pause  Q quit", A_DIM);
    if (g->over) {
        center_text(scr_rows / 2 - 1, "G A M E   O V E R", A_BOLD);
        center_text(scr_rows / 2 + 1, "R = play again    Q = back to robot hand", 0);
    } else if (g->paused) {
        center_text(scr_rows / 2, "PAUSED", A_BOLD);
    }
    refresh();
}

/* ---------- entry point ---------- */

void asteroids_run(void (*background)(void))
{
    Game g;
    int running = 1, ch;

    wtimeout(stdscr, 0);
    if (has_colors()) {
        init_pair(CP_SHIP, COLOR_CYAN, -1);
        init_pair(CP_AST, COLOR_WHITE, -1);
        init_pair(CP_UFO, COLOR_RED, -1);
        init_pair(CP_SHOT, COLOR_YELLOW, -1);
    }
    srand((unsigned)io_millis());
    getmaxyx(stdscr, scr_rows, scr_cols);
    W = scr_cols; H = (scr_rows - 1) * 2;
    game_init(&g);

    while (running) {
        unsigned long long t0 = io_millis(), dt;

        getmaxyx(stdscr, scr_rows, scr_cols);
        if (scr_cols < 40 || scr_rows < 12) {
            erase();
            mvprintw(0, 0, "Terminal too small");
            refresh();
        }
        W = scr_cols; H = (scr_rows - 1) * 2;

        while ((ch = getch()) != ERR) {
            switch (ch) {
            case 'q': case 'Q': running = 0; break;
            case 'p': case 'P': if (!g.over) g.paused = !g.paused; break;
            case 'r': case 'R': if (g.over) game_init(&g); break;
            case KEY_LEFT:  case 'a': case 'A':
                g.ship.rot_dir = -1; g.ship.rot_t = 2; break;
            case KEY_RIGHT: case 'd': case 'D':
                g.ship.rot_dir = 1;  g.ship.rot_t = 2; break;
            case KEY_UP:    case 'w': case 'W':
                g.ship.thrust_t = 2; break;
            case ' ':
                if (!g.paused) fire(&g);
                break;
            case 'h': case 'H':
                if (!g.paused) hyperspace(&g);
                break;
            default: break;
            }
        }

        if (background)
            background();

        if (scr_cols >= 40 && scr_rows >= 12) {
            if (!g.paused)
                update(&g);
            draw(&g);
        }

        dt = io_millis() - t0;
        if (dt < FRAME_MS)
            napms((int)(FRAME_MS - dt));
    }
}
