/* main.c - ncurses GUI for the 5-servo robot hand.
 *
 * Buttons 1-5 : snap a finger open/closed (arrows nudge the angle)
 * Button 6    : auto mode, angles come from the Python vision process
 *
 * Usage: handgui [COMx] [tcp_port]
 *   Without COMx the GUI runs in simulation mode (no Arduino).
 */
#include <ncurses.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io.h"
#include "rhythm.h"

static void launch_secret(void);

/* ---- Tunables (per finger: thumb, index, middle, ring, pinky) ---- */
static const int OPEN_ANGLE[NUM_FINGERS]   = {   0,   0,   0,   0,   0 };
static const int CLOSED_ANGLE[NUM_FINGERS] = { 150, 150, 150, 150, 150 };

#define DEFAULT_TCP_PORT  5005
#define TICK_MS           20      /* servo update period                  */
#define MAX_STEP_DEG      4.0     /* max deg moved per tick (200 deg/s)   */
#define GAME_STEP_DEG     30.0    /* faster ramp while the rhythm game is open */
#define NUDGE_DEG         5       /* arrow key step                       */
#define SIGNAL_TIMEOUT_MS 500     /* vision considered lost after this    */

#define BTN_W   11
#define BTN_H   5
#define BTN_Y   3
#define BTN_X0  1
#define NUM_BTN 7                 /* 5 fingers + auto + secret */

static const char *NAMES[NUM_FINGERS] = { "THUMB", "INDEX", "MIDDLE", "RING", "PINKY" };

static double cur[NUM_FINGERS];   /* angle currently commanded (ramped)   */
static int    tgt[NUM_FINGERS];   /* target angle                         */
static int    selected = 0;
static int    auto_mode = 0;
static unsigned long long last_rx = 0;
static int    have_rx = 0;
static int    last_curl[NUM_FINGERS];
static char   msg[96] = "";
static double max_step = MAX_STEP_DEG;   /* current ramp limit, deg per tick */
static int    demo_active = 0;           /* rhythm demo drives the fingers   */

static int is_closed(int i)
{
    return abs(tgt[i] - CLOSED_ANGLE[i]) < abs(tgt[i] - OPEN_ANGLE[i]);
}

static int clamp_angle(int i, int a)
{
    int lo = OPEN_ANGLE[i] < CLOSED_ANGLE[i] ? OPEN_ANGLE[i] : CLOSED_ANGLE[i];
    int hi = OPEN_ANGLE[i] < CLOSED_ANGLE[i] ? CLOSED_ANGLE[i] : OPEN_ANGLE[i];
    return a < lo ? lo : (a > hi ? hi : a);
}

static int signal_ok(unsigned long long now)
{
    return net_client_connected() && have_rx && (now - last_rx) < SIGNAL_TIMEOUT_MS;
}

static void toggle_finger(int i)
{
    if (auto_mode)
        return; /* toggles are disabled in auto mode */
    tgt[i] = is_closed(i) ? OPEN_ANGLE[i] : CLOSED_ANGLE[i];
    selected = i;
}

static void nudge_finger(int i, int dir)
{
    int sign = CLOSED_ANGLE[i] >= OPEN_ANGLE[i] ? 1 : -1;
    if (auto_mode)
        return;
    tgt[i] = clamp_angle(i, tgt[i] + dir * sign * NUDGE_DEG);
}

static void set_auto(int on)
{
    int i;
    auto_mode = on;
    if (!on) {
        /* Freeze at the current position so leaving auto never jumps. */
        for (i = 0; i < NUM_FINGERS; i++)
            tgt[i] = clamp_angle(i, (int)(cur[i] + 0.5));
    }
}

static void on_click(int x, int y)
{
    int b;
    if (y < BTN_Y || y >= BTN_Y + BTN_H || x < BTN_X0)
        return;
    b = (x - BTN_X0) / BTN_W;
    if (b < 0 || b >= NUM_BTN)
        return;
    if (b == 6)
        launch_secret();
    else if (b == 5)
        set_auto(!auto_mode);
    else
        toggle_finger(b);
}

static void tick(unsigned long long now)
{
    static int last_sent[NUM_FINGERS] = { -1, -1, -1, -1, -1 };
    int i, out[NUM_FINGERS], changed = 0;

    for (i = 0; i < NUM_FINGERS; i++) {
        double d = tgt[i] - cur[i];
        if (d > max_step)       d = max_step;
        else if (d < -max_step) d = -max_step;
        cur[i] += d;
        out[i] = (int)(cur[i] + 0.5);
        if (out[i] != last_sent[i])
            changed = 1;
    }
    (void)now;

    if (changed) {
        if (serial_is_open() && serial_send_angles(out) != 0)
            snprintf(msg, sizeof msg, "Serial write failed");
        memcpy(last_sent, out, sizeof out);
    }
}

/* Polls vision and updates the servos. Called every UI frame, and also every
 * game frame while the secret game is open so the hand keeps working. */
static void service(void)
{
    static unsigned long long last_tick = 0;
    unsigned long long now = io_millis();
    int frame[NUM_FINGERS], i;

    /* Vision frames: curl 0 (open) .. 100 (closed). */
    if (net_poll(frame)) {
        last_rx = now;
        have_rx = 1;
        memcpy(last_curl, frame, sizeof frame);
        if (auto_mode && !demo_active) {
            for (i = 0; i < NUM_FINGERS; i++)
                tgt[i] = clamp_angle(i, OPEN_ANGLE[i] +
                    (CLOSED_ANGLE[i] - OPEN_ANGLE[i]) * frame[i] / 100);
        }
    }

    if (now - last_tick >= TICK_MS) {
        last_tick = now;
        tick(now);
    }
}

/* ---- hooks for the rhythm game ---- */
static int saved_auto = 0;

static int host_signal_ok(void)
{
    return signal_ok(io_millis());
}

static void host_get_curl(int curl[NUM_FINGERS])
{
    memcpy(curl, last_curl, sizeof(int) * NUM_FINGERS);
}

/* Auto mode makes the robot hand mirror the player while they play. The
 * ramp is faster so fingers can keep up with the music. */
static void host_enter(void)
{
    saved_auto = auto_mode;
    set_auto(1);
    max_step = GAME_STEP_DEG;
}

static void host_leave(void)
{
    demo_active = 0;
    max_step = MAX_STEP_DEG;
    /* Switch auto off without freezing the fingers in place: they finish
     * moving to their current targets (an open hand after a demo), so
     * nothing is left stuck half-closed. */
    if (!saved_auto)
        auto_mode = 0;
}

/* Demo mode: the game plays itself and moves the robot fingers directly. */
static void host_set_demo(int on)
{
    int i;
    demo_active = on;
    for (i = 0; i < NUM_FINGERS; i++)       /* start and end with an open hand */
        tgt[i] = OPEN_ANGLE[i];
}

static void host_press(int lane, int down)
{
    if (lane < 0 || lane >= NUM_FINGERS)
        return;
    tgt[lane] = down ? CLOSED_ANGLE[lane] : OPEN_ANGLE[lane];
}

static void launch_secret(void)
{
    RhythmHost host;
    memset(&host, 0, sizeof host);
    host.service   = service;
    host.signal_ok = host_signal_ok;
    host.get_curl  = host_get_curl;
    host.enter     = host_enter;
    host.leave     = host_leave;
    host.press     = host_press;
    host.set_demo  = host_set_demo;
    rhythm_run(&host);
    wtimeout(stdscr, TICK_MS);
    flushinp();
    clear();
}

static void draw_button(int b)
{
    int x = BTN_X0 + b * BTN_W, y = BTN_Y;
    int active, attr;
    char label[16], state[16];

    if (b == 6) {
        snprintf(label, sizeof label, "9 SECRET");
        snprintf(state, sizeof state, "???");
        active = 0;
        attr = COLOR_PAIR(5);
    } else if (b == 5) {
        snprintf(label, sizeof label, "6 AUTO");
        snprintf(state, sizeof state, "%s", auto_mode ? "ON" : "OFF");
        active = auto_mode;
        attr = COLOR_PAIR(auto_mode ? 2 : 1);
    } else {
        snprintf(label, sizeof label, "%d %s", b + 1, NAMES[b]);
        snprintf(state, sizeof state, "%s", is_closed(b) ? "CLOSED" : "OPEN");
        active = is_closed(b);
        attr = COLOR_PAIR(active ? 2 : 1);
        if (auto_mode)
            attr = COLOR_PAIR(3) | A_DIM; /* disabled */
    }
    (void)active;
    if (b == selected && b < NUM_FINGERS)
        attr |= A_BOLD;

    attron(attr);
    mvhline(y, x, ' ', BTN_W - 1);
    mvhline(y + 1, x, ' ', BTN_W - 1);
    mvhline(y + 2, x, ' ', BTN_W - 1);
    mvhline(y + 3, x, ' ', BTN_W - 1);
    mvhline(y + 4, x, ' ', BTN_W - 1);
    mvprintw(y + 1, x + (BTN_W - 1 - (int)strlen(label)) / 2, "%s", label);
    mvprintw(y + 3, x + (BTN_W - 1 - (int)strlen(state)) / 2, "%s", state);
    attroff(attr);
    if (b == selected && b < NUM_FINGERS)
        mvprintw(y + 4, x + (BTN_W - 1) / 2, "^");
}

static void draw(unsigned long long now, const char *port, unsigned short tcp_port)
{
    int i, ok = signal_ok(now);

    erase();
    mvprintw(0, 1, "ROBOT HAND CONTROL");
    mvprintw(1, 1, "Serial: %s   Vision: tcp://127.0.0.1:%u",
             serial_is_open() ? port : "SIMULATION (no Arduino)", tcp_port);

    for (i = 0; i < NUM_BTN; i++)
        draw_button(i);

    mvprintw(9, 1, "Mode: %s", auto_mode ? "AUTO (vision)" : "MANUAL");
    if (auto_mode || net_client_connected()) {
        if (ok) {
            attron(COLOR_PAIR(2));
            mvprintw(9, 25, "[VISION OK]");
            attroff(COLOR_PAIR(2));
        } else {
            attron(COLOR_PAIR(4) | A_BOLD);
            mvprintw(9, 25, auto_mode ? "[NO SIGNAL - holding last angles]"
                                      : "[no hand detected]");
            attroff(COLOR_PAIR(4) | A_BOLD);
        }
    } else {
        mvprintw(9, 25, "[vision not connected]");
    }

    for (i = 0; i < NUM_FINGERS; i++) {
        int span = abs(CLOSED_ANGLE[i] - OPEN_ANGLE[i]);
        int fill = span ? (int)(abs((int)(cur[i] + 0.5) - OPEN_ANGLE[i]) * 20.0 / span + 0.5) : 0;
        int k;
        mvprintw(11 + i, 1, "%c %-7s [", i == selected ? '>' : ' ', NAMES[i]);
        for (k = 0; k < 20; k++)
            addch(k < fill ? '#' : '-');
        printw("] %3d deg (target %3d)", (int)(cur[i] + 0.5), tgt[i]);
        if (have_rx)
            printw("  curl %3d%%", last_curl[i]);
    }

    mvprintw(17, 1, "Keys: 1-5 toggle | 6/A auto | 9 secret | <-/-> select | UP close / DOWN open | SPACE toggle | Q quit");
    if (msg[0])
        mvprintw(18, 1, "%s", msg);
    refresh();
}

int main(int argc, char **argv)
{
    const char *port = argc > 1 ? argv[1] : NULL;
    unsigned short tcp_port = argc > 2 ? (unsigned short)atoi(argv[2]) : DEFAULT_TCP_PORT;
    int i, running = 1;

    for (i = 0; i < NUM_FINGERS; i++) {
        cur[i] = OPEN_ANGLE[i];
        tgt[i] = OPEN_ANGLE[i];
    }

    if (port) {
        printf("Opening %s (waiting for Arduino reset)...\n", port);
        if (serial_open(port) != 0) {
            fprintf(stderr, "Could not open %s. Check the port name and that no other program (Arduino IDE serial monitor) is using it.\n", port);
            return 1;
        }
    }
    if (net_start(tcp_port) != 0) {
        fprintf(stderr, "Could not listen on 127.0.0.1:%u (port in use?).\n", tcp_port);
        serial_close();
        return 1;
    }

    initscr();
    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    curs_set(0);
    wtimeout(stdscr, TICK_MS);
    mousemask(BUTTON1_PRESSED | BUTTON1_CLICKED, NULL);
    if (has_colors()) {
        start_color();
        use_default_colors();
        init_pair(1, COLOR_WHITE, COLOR_BLUE);   /* open / off   */
        init_pair(2, COLOR_BLACK, COLOR_GREEN);  /* closed / on  */
        init_pair(3, COLOR_WHITE, COLOR_BLACK);  /* disabled     */
        init_pair(4, COLOR_RED, -1);             /* warning      */
        init_pair(5, COLOR_WHITE, COLOR_MAGENTA);/* secret       */
    }

    while (running) {
        int ch = getch();
        unsigned long long now = io_millis();

        switch (ch) {
        case 'q': case 'Q':
            running = 0;
            break;
        case '1': case '2': case '3': case '4': case '5':
            toggle_finger(ch - '1');
            break;
        case '6': case 'a': case 'A':
            set_auto(!auto_mode);
            break;
        case '9':
            launch_secret();
            break;
        case ' ':
            toggle_finger(selected);
            break;
        case KEY_LEFT:
            selected = (selected + NUM_FINGERS - 1) % NUM_FINGERS;
            break;
        case KEY_RIGHT:
            selected = (selected + 1) % NUM_FINGERS;
            break;
        case KEY_UP:
            nudge_finger(selected, +1);
            break;
        case KEY_DOWN:
            nudge_finger(selected, -1);
            break;
        case KEY_MOUSE: {
            MEVENT ev;
            if (getmouse(&ev) == OK)
                on_click(ev.x, ev.y);
            break;
        }
        default:
            break;
        }

        service();
        draw(now, port ? port : "", tcp_port);
    }

    endwin();
    net_stop();
    serial_close();
    return 0;
}
