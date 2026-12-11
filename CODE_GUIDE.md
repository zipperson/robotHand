# Code Guide

An in-depth walkthrough of every part of the robot hand project.

## 1. Big picture

```
 webcam
   |
   v
 vision/hand_vision.py          (Python, MediaPipe)
   |  TCP 127.0.0.1:5005, lines like "C 12 80 75 3 0\n"
   v
 gui/handgui.exe                (C, ncurses, Win32)
   |  USB serial 115200 baud, lines like "S 0 150 150 0 30\n"
   v
 firmware/hand_servos.ino       (Arduino, Servo.h)
   |
   v
 5 servos: thumb, index, middle, ring, pinky
```

Design decisions:

- **Only the C program touches the COM port.** Only one process can open a COM port at a time, so Python never touches serial. If Python crashes, the hand stays safe and the GUI keeps working.
- **Text protocols.** Both links are newline-terminated ASCII. You can test either by hand (for example with `telnet 127.0.0.1 5005` and typing `C 0 0 100 100 0`).
- **Windows code is isolated in `io.c`.** `windows.h` and `ncurses.h` define clashing macros, so they are never included in the same file. `main.c` and `asteroids.c` only see the small API in `io.h`.
- **Vision decides *how closed* each finger is, the GUI decides *what angle* that means.** Python sends curl 0-100. The C side maps it onto each finger's open/closed angles, so servo calibration lives in one place.

### File map

| File | Language | Role |
|---|---|---|
| `gui/main.c` | C | UI, state machine, servo ramping, glue |
| `gui/io.h`, `gui/io.c` | C | Win32 serial port, Winsock TCP server, clock |
| `gui/asteroids.h`, `gui/asteroids.c` | C | Secret Asteroids game |
| `vision/hand_vision.py` | Python | Camera, MediaPipe, curl calculation, TCP client |
| `vision/requirements.txt` | - | Pinned `mediapipe==0.10.14` |
| `firmware/hand_servos/hand_servos.ino` | Arduino C++ | Parses serial lines, drives servos |
| `Makefile` | make | Builds `gui/handgui.exe` |
| `README.md` | - | Setup and usage |

---

## 2. Protocols

### GUI -> Arduino (serial)
```
S <thumb> <index> <middle> <ring> <pinky>\n
```
Integer angles 0-180. Example: `S 0 150 150 0 30`. The GUI only sends a line when at least one rounded angle changed since the last send, which avoids flooding the port while the hand is still.

### Python -> GUI (TCP)
```
C <thumb> <index> <middle> <ring> <pinky>\n
```
Integer curl 0 (fully open) to 100 (fully closed). Values outside the range are clamped by the receiver. Python sends **nothing** when no hand is visible. The GUI interprets the silence as "no signal" and holds the last angles.

Malformed lines are ignored on both sides (the Arduino drops the whole line if any number is missing; the GUI parser returns 0 and discards it).

---

## 3. `gui/io.h` and `gui/io.c`

The Windows-specific layer. Public API (in `io.h`):

| Function | Purpose |
|---|---|
| `io_millis()` | Milliseconds since boot (`GetTickCount64`). Used for timing everywhere. |
| `serial_open(port)` | Opens e.g. `"COM3"`. Returns 0 or -1. |
| `serial_is_open()` | True if the port is open. |
| `serial_send_angles(a[5])` | Formats and writes the `S ...` line. |
| `serial_close()` | Closes the handle. |
| `net_start(port)` | Starts the localhost TCP server. |
| `net_poll(curl[5])` | Non-blocking. Returns 1 if a new valid frame arrived. |
| `net_client_connected()` | True if Python is currently connected. |
| `net_stop()` | Closes sockets and Winsock. |

### Serial (`serial_open`)
1. The path is built as `\\.\COM3`. This prefix form is required for COM ports above 9 and works for all of them.
2. `CreateFileA` opens the port with exclusive access (share mode 0). That is why the Arduino IDE serial monitor must be closed.
3. `GetCommState` / `SetCommState` configure a `DCB`: 115200 baud, 8 data bits, no parity, 1 stop bit, DTR enabled.
4. `SetCommTimeouts` sets a 50 ms total write timeout so a stuck port can never freeze the GUI for long.
5. `Sleep(2000)`: most Arduinos reset when the port is opened (the DTR line toggles). The bootloader needs about 2 seconds before the sketch runs, so the first commands would otherwise be lost.
6. `PurgeComm` discards any boot chatter.

`serial_send_angles` uses `snprintf` into a 64-byte buffer and one `WriteFile`. It returns -1 if fewer bytes were written than expected, and `main.c` shows "Serial write failed".

### TCP server
- `net_start` calls `WSAStartup`, creates a socket, sets `SO_REUSEADDR` (so restarting the GUI doesn't hit "address in use"), and binds to `INADDR_LOOPBACK`. **Binding to loopback only means nothing on your network can connect.**
- The listening socket and the client socket are both set non-blocking with `ioctlsocket(FIONBIO)`, so `net_poll` never stalls the UI.
- One client at a time. If no client is connected, `net_poll` tries `accept()`. If one is connected, it reads.

### `net_poll` in detail
1. `recv` appends into a 512-byte buffer `g_rx`.
2. While the buffer contains a `\n`, the line is cut out, parsed, and removed (`memmove` shifts the remainder). TCP is a byte stream, so one `recv` can contain half a line or three lines; this loop handles both.
3. `parse_line` requires the prefix `C `, then reads five integers with `strtol`, clamping each to 0-100. If any number is missing, the line is rejected.
4. If several frames arrive in one poll, the **latest valid one wins**, which keeps latency low.
5. `recv` returning 0 means the client closed; a failure other than `WSAEWOULDBLOCK` means a broken connection. Both call `drop_client()` so a new client can connect.
6. If the buffer fills without a newline (garbage data), it is reset to resynchronize.

---

## 4. `gui/main.c`

### Constants and tunables (top of file)
- `OPEN_ANGLE[5]` / `CLOSED_ANGLE[5]`: per-finger servo angles. Defaults are 0 and 150. If a servo is mounted so it moves the wrong way, swap its two numbers; every function uses the sign of `closed - open`, so reversed servos work automatically.
- `TICK_MS` (20): servo update period, also the `getch` timeout.
- `MAX_STEP_DEG` (4.0): maximum degrees per tick, i.e. 200 deg/s. This is the smooth ramp that protects the mechanics from instant jumps.
- `NUDGE_DEG` (5): arrow-key step.
- `SIGNAL_TIMEOUT_MS` (500): how long without a vision frame before "NO SIGNAL".
- Button geometry: `BTN_W` 11, `BTN_H` 5, `NUM_BTN` 7 (5 fingers + auto + secret).

### State variables
| Variable | Meaning |
|---|---|
| `cur[i]` | The angle currently being commanded (a `double`, ramped toward the target). |
| `tgt[i]` | The angle the finger should reach. |
| `selected` | Finger highlighted for arrow-key nudging. |
| `auto_mode` | 1 while vision controls the fingers. |
| `last_rx`, `have_rx` | When the last vision frame arrived, and whether any ever has. |
| `last_curl[i]` | Last curl values, displayed on screen. |
| `msg` | Error line shown at the bottom. |

There is no separate "is closed" flag. `is_closed(i)` derives it from the target: a finger counts as closed if its target is nearer the closed angle than the open one. This keeps the display correct after a nudge, and it can't go out of sync.

### Functions

**`clamp_angle(i, a)`** limits an angle to the range between that finger's open and closed angle, regardless of which is larger.

**`signal_ok(now)`** is true when Python is connected, at least one frame has arrived, and the last one is less than `SIGNAL_TIMEOUT_MS` old.

**`toggle_finger(i)`** does nothing in auto mode. Otherwise it sets the target to the opposite endpoint, and selects that finger.

**`nudge_finger(i, dir)`** moves the target by `NUDGE_DEG` toward closed (`dir = +1`) or open (`dir = -1`), clamped. The `sign` variable makes "up = closing" correct even for reversed servos. Ignored in auto mode.

**`set_auto(on)`** switches modes. When turning auto **off**, every target is set to the finger's current commanded angle. Without this, the hand would lurch back to whatever stale manual target existed.

**`on_click(x, y)`** converts a mouse position into a button index: `(x - BTN_X0) / BTN_W` when the row is within the button strip. Index 6 launches the game, 5 toggles auto, 0-4 toggle a finger.

**`tick(now)`** is the servo engine, run every `TICK_MS`:
1. For each finger, compute `d = tgt - cur`, clamp it to +-`MAX_STEP_DEG`, add to `cur`.
2. Round to an integer angle.
3. If any rounded angle differs from the last one sent, send all five over serial and remember them.

This is a rate limiter: the output approaches the target linearly at a bounded speed, so a vision glitch or a button press never snaps a servo.

**`service()`** is called every UI frame and every game frame. It polls the TCP socket and, in auto mode, converts each curl to a target:
```
tgt[i] = OPEN_ANGLE[i] + (CLOSED_ANGLE[i] - OPEN_ANGLE[i]) * curl / 100
```
It then runs `tick` if 20 ms have passed. Because the game calls it too, the hand keeps following you while Asteroids is open.

**`launch_secret()`** calls `asteroids_run(service)`. When the game returns it restores the `getch` timeout, flushes pending keys, and clears the screen so no game graphics remain.

**`draw_button(b)` / `draw(...)`** render everything with `erase()` then `refresh()` each frame. ncurses only sends differences to the terminal, so this does not flicker. Colors: blue = open/off, green = closed/on, dimmed grey = disabled (auto mode), magenta = secret, red = warnings. The bars show how far each finger is between its open and closed angle.

**`main()`**
1. Parses `argv`: optional COM port, optional TCP port. No COM port means **simulation mode**, which is useful for developing without hardware.
2. Opens serial and the TCP server **before** `initscr()`, so errors print as normal text instead of being wiped by ncurses.
3. Sets up ncurses: `cbreak`, `noecho`, `keypad(TRUE)` (arrow keys), hidden cursor, `wtimeout(TICK_MS)` (so `getch` waits at most 20 ms, giving a ~50 Hz loop), mouse events, and color pairs.
4. Loop: read a key, dispatch it, call `service()`, draw.
5. On quit: `endwin`, `net_stop`, `serial_close`.

### Key bindings
`1`-`5` toggle, `6` or `A` auto, `9` secret, arrows select/nudge, `SPACE` toggle selected, `Q` quit, mouse click on a button.

---

## 5. `gui/asteroids.c`

The game is self-contained: `asteroids_run(void (*background)(void))` takes over the screen, runs its own loop at about 30 fps, and returns when the player quits. The `background` callback is called once per frame (the GUI passes `service`).

### Coordinate system
Terminal cells are about twice as tall as they are wide. If positions were stored in cells, a ship rotating would look squashed and an asteroid moving diagonally would look wrong. So the world uses **isotropic units**: 1 column = 1 unit and **1 row = 2 units**. Width `W` equals the number of columns, and height `H` is `(rows - 1) * 2`. `plot()` converts back: `col = x`, `row = y / 2 + 1` (row 0 is the HUD). `W` and `H` are recomputed every frame, so resizing the terminal works.

### Data structures
- `Asteroid`: position, velocity, rotation `a`, spin, size (1 small, 2 medium, 3 large), and 10 random radius factors `r[]` that make each rock a unique lumpy polygon.
- `Ship`: position, velocity, angle, plus timers (`respawn`, `invuln`, `cooldown`, `thrust_t`, `rot_t`).
- `Shot`: reused for player bullets, saucer bullets and explosion debris (position, velocity, `life` in frames; `life <= 0` means the slot is free).
- `Ufo`: the saucer.
- `Game`: everything above in fixed-size arrays (48 asteroids, 4 player shots, 3 saucer shots, 96 debris). No `malloc`, so there are no leaks and resets are a single `memset`.

### Math helpers
- `wrap(x, y)` keeps a point inside the world using `fmod`.
- `wd(a, b, span)` returns the **shortest signed difference** on a wrapping axis. Collision checks and the saucer's aiming use it so objects interact across screen edges. For example, a rock at x=1 and a ship at x=79 on an 80-wide world are 2 units apart, not 78.
- `hit(...)` is a circle-vs-circle test built on `wd`.
- `line(...)` draws by sampling points along the segment, two per unit of length so no gaps appear, and calls `plot` for each.

### Input model
A terminal sends **key presses, not key releases**, so "hold to thrust" can't be detected directly. Instead each press sets a short timer: rotation lasts 2 frames, thrust lasts 2 frames. Holding a key generates repeated presses that keep refreshing the timer, so the motion is continuous, and a single tap gives a small controlled nudge. All pending keys are drained each frame.

### Game rules in `update()` (order matters)
1. **Ship:** apply rotation and thrust (acceleration 0.07 per frame along the facing direction), cap speed at 2.2, apply slight friction (0.995), move, wrap. If dead, count down `respawn`, then respawn at the center **only when `center_clear`** (no asteroid or saucer nearby).
2. **Projectiles and debris:** move and age.
3. **Asteroids:** move, spin, wrap, count them.
4. **Saucer:** moves horizontally, changes vertical direction every 30-70 frames, fires periodically, leaves at the far edge. A large saucer shoots randomly. A small saucer aims at the ship with a little error. It spawns when `ufo_timer` runs out and there are asteroids on screen.
5. **Player shots** vs asteroids and saucer. A hit asteroid calls `destroy_ast`, which scores (large 20, medium 50, small 100), makes debris, and splits into two asteroids one size smaller that inherit half the parent's velocity. The saucer is worth 200 (large) or 1000 (small).
6. **Ship collisions** with asteroids, the saucer, and saucer bullets. Skipped while `invuln > 0` (100 frames after respawn; the ship blinks).
7. **Level progression:** when no asteroids or saucer remain for 60 frames, the level increases, and a new wave spawns. A wave has `3 + level` large asteroids (max 10) at least 20 units from the center, with speed up 8 percent per level (max 2x).

Scoring grants an extra life every 10,000 points. Lives reach 0 -> game over; `R` restarts, `Q` exits. The high score persists for the session.

### Rendering
`draw()` clears the screen, prints the HUD on row 0, then draws asteroids (polygons), saucer, ship (three lines, a flame when thrusting), shots (`+` for yours, `*` for the saucer) and debris. The ship is skipped on alternating frames while invulnerable to make it blink. Colors use pairs 6-9 defined in `asteroids_run`.

---

## 6. `vision/hand_vision.py`

### Pipeline per frame
1. `cv2.VideoCapture(index, cv2.CAP_DSHOW)` reads from the webcam (DirectShow is the most reliable backend on Windows).
2. Convert BGR to RGB and run `mp.solutions.hands.Hands`.
3. If a hand is found, compute five curl values, smooth them, and send a frame. If not, send nothing.

### Curl computation
MediaPipe returns 21 landmarks per hand (wrist = 0; each finger has four points from base to tip). The script uses `multi_hand_world_landmarks`, which are **metric 3D coordinates centered on the hand**, rather than image coordinates. Because the angles are computed in 3D, curl stays correct when you rotate your hand or point it at the camera.

- `joint_angle(a, b, c)` returns the angle at point `b` between segments `b->a` and `b->c`, using the dot product and `acos` (input clamped to [-1, 1] to avoid math errors from rounding).
- `FINGER_JOINTS` lists, per finger, the landmark triples to measure. Index to pinky use (MCP, PIP, TIP): a straight finger is near 180 degrees, a bent one is much smaller. The thumb averages two joints because it bends differently.
- `ANGLE_RANGE` gives `(open_angle, closed_angle)` per finger. `finger_curl` maps the measured angle linearly: `(open - angle) / (open - closed)`, clamped to 0-1. **These numbers are the main thing to tune.** If an open hand shows curl above 0, lower that finger's open value; if a fist doesn't reach 100, raise its closed value.

### Smoothing
An exponential moving average: `smooth = alpha * raw + (1 - alpha) * smooth` with `--alpha` default 0.5. Lower values give a steadier but slower response. When the hand disappears the filter is reset, so it doesn't blend an old pose with a new one.

### `Link` class
A TCP client that connects lazily and **reconnects automatically**. On failure it waits 1 second before retrying, so the script can be started before or after the GUI, and survives the GUI restarting. `TCP_NODELAY` disables Nagle's algorithm so small frames are not delayed.

### Preview window
Draws the landmarks, mirrored like a mirror (use `--no-mirror` to disable), plus connection status and curl values. `ESC` quits. `--no-preview` disables the window for lower CPU use.

### Command-line options
`--camera N`, `--host`, `--port`, `--alpha`, `--no-preview`, `--no-mirror`.

---

## 7. `firmware/hand_servos/hand_servos.ino`

- `SERVO_PINS = {3, 5, 6, 9, 10}` in finger order. Change these to match your wiring.
- `setup()` opens serial at 115200, attaches each servo, and writes angle 0 so the hand starts open.
- `loop()` reads one byte at a time into a 48-byte line buffer. On `\n` it calls `applyLine`; `\r` is ignored; on overflow the buffer resets to resync.
- `applyLine` requires the `S ` prefix and reads five numbers with `strtol`. If any number is missing the **entire line is ignored**, so a corrupted line never moves just some of the servos. Each angle is `constrain`ed to 0-180 and sent with `Servo.write`.

Hardware notes: servos can draw an amp or more each under load, so power them from an external 5 V supply, never from the Arduino's 5 V pin. Connect that supply's ground to the Arduino's ground, otherwise the signal has no reference and servos will jitter.

---

## 8. `Makefile`

- Detects ncurses with `pkg-config`, preferring `ncursesw`. If `pkg-config` finds nothing it falls back to `-I/mingw64/include/ncurses -lncursesw`.
- `main.o` and `asteroids.o` get the ncurses flags. `io.o` does not, because it must not see ncurses headers.
- The link line adds `-lws2_32` (Winsock) and `-lm` (math, used by the game).
- `make clean` removes the objects and the executable.

---

## 9. How a toggle press travels end to end

1. You press `3`. `main()` calls `toggle_finger(2)`, which sets `tgt[2]` to the closed angle (150).
2. Every 20 ms `tick()` moves `cur[2]` 4 degrees closer and sends `S ...` if the integer angle changed.
3. `serial_send_angles` writes the line through `WriteFile`.
4. The Arduino assembles the line in `loop()`, parses it in `applyLine`, and calls `servos[2].write(angle)`.
5. The servo moves; in about 0.75 s (150 / 200 deg/s) the finger is closed.

## 10. How auto mode travels end to end

1. `hand_vision.py` measures joint angles, converts them to curl, smooths them, and sends `C 5 80 78 4 2`.
2. `net_poll` receives and parses the line. `service()` stores the curl for display and, in auto mode, converts it to angle targets.
3. From here the path is identical to a toggle press: `tick()` ramps and sends.
4. If frames stop for 500 ms, `signal_ok` becomes false, the GUI shows NO SIGNAL, and nothing updates the targets, so the hand holds still.

## 11. Common adjustments

| Goal | Where |
|---|---|
| A servo moves the wrong way | Swap its entries in `OPEN_ANGLE` / `CLOSED_ANGLE` (`gui/main.c`) |
| Fingers too fast or slow | `MAX_STEP_DEG` (`gui/main.c`) |
| Open hand reads above 0% | Lower that finger's open angle in `ANGLE_RANGE` (`hand_vision.py`) |
| Jittery tracking | Lower `--alpha` |
| Different Arduino pins | `SERVO_PINS` (`.ino`) |
| Different TCP port | Second argument to `handgui.exe` and `--port` in Python |
| Game too hard or easy | Constants at the top of `asteroids.c` and the speed values in `update()` |
