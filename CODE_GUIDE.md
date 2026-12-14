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
 firmware/hand_servos.ino       (Arduino, PCA9685 over I2C)
   |
   v
 5 servos: thumb, index, middle, ring, pinky
```

Design decisions:

- **Only the C program touches the COM port.** Only one process can open a COM port at a time, so Python never touches serial. If Python crashes, the hand stays safe and the GUI keeps working.
- **Text protocols.** Both links are newline-terminated ASCII. You can test either by hand (for example with `telnet 127.0.0.1 5005` and typing `C 0 0 100 100 0`).
- **Windows code is isolated in `io.c`.** `windows.h` and `ncurses.h` define clashing macros, so they are never included in the same file. `main.c` and `rhythm.c` only see the small API in `io.h`.
- **Game rules are separate from the screen.** `rhythm_logic.c` and `songs.c` contain no ncurses and no Windows code, so `make test` can check the rules (timing windows, scoring, pause, song charts, demo timing) without a terminal.
- **Vision decides *how closed* each finger is, the GUI decides *what angle* that means.** Python sends curl 0-100. The C side maps it onto each finger's open/closed angles, so servo calibration lives in one place.

### File map

| File | Language | Role |
|---|---|---|
| `gui/main.c` | C | UI, state machine, servo ramping, glue |
| `gui/io.h`, `gui/io.c` | C | Win32 serial port, Winsock TCP server, clock, WAV sound (MCI) |
| `gui/rhythm.h`, `gui/rhythm.c` | C | Secret rhythm game: menu, screen, input loop, demo mode |
| `gui/rhythm_logic.h`, `gui/rhythm_logic.c` | C | Rhythm game rules (pure logic, unit tested) |
| `gui/songs.h`, `gui/songs.c` | C | Song charts and the chart parser |
| `tests/test_rhythm.c` | C | Unit tests for the game rules and songs (`make test`) |
| `tests/audio_smoke.c` | C | Plays every game sound once (`make audio-smoke`) |
| `tools/gen_sounds.py` | Python | Generates `assets/sounds/*.wav` |
| `assets/sounds/` | WAV | One note per lane plus a miss buzz |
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
| `audio_init()` | Finds `assets/sounds` and opens the WAV files. Returns how many of the 6 loaded (0 = silent). |
| `audio_play(n)` | Plays sound 0-4 (a lane's note) or `AUDIO_MISS`. Returns at once. Ignored if not loaded. |
| `audio_close()` | Closes the sounds. |

### Audio (`audio_init`, `audio_play`)
- Sounds play through Windows MCI (`mciSendStringA`, library `winmm`). Each sound gets its own alias (`rhy0` to `rhy5`), so notes on different lanes can overlap. A single `PlaySound` call could not do that, since a new sound cuts off the previous one.
- `audio_play` sends `seek ... to start` then `play ...` without `wait`, so it never blocks the game loop. Replaying a sound that is still playing restarts it.
- The folder is searched at `<exe folder>\..\assets\sounds`, then `<exe folder>\assets\sounds`, then `assets\sounds` under the current directory. If the files are missing the game runs silently and the menu says so.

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
1. For each finger, compute `d = tgt - cur`, clamp it to +-`max_step`, add to `cur`. `max_step` is `MAX_STEP_DEG` (4) normally and `GAME_STEP_DEG` (30) while the rhythm game is open, because a 0.75 s finger swing is far too slow for music.
2. Round to an integer angle.
3. If any rounded angle differs from the last one sent, send all five over serial and remember them.

This is a rate limiter: the output approaches the target linearly at a bounded speed, so a vision glitch or a button press never snaps a servo.

**`service()`** is called every UI frame and every game frame. It polls the TCP socket and, in auto mode, converts each curl to a target:
```
tgt[i] = OPEN_ANGLE[i] + (CLOSED_ANGLE[i] - OPEN_ANGLE[i]) * curl / 100
```
It then runs `tick` if 20 ms have passed. Because the game calls it too, the hand keeps following you while the rhythm game is open. While `demo_active` is set (the robot is playing a demo), the curl-to-angle step is skipped so vision cannot fight the demo.

**`launch_secret()`** fills a `RhythmHost` struct with hooks and calls `rhythm_run(&host)`. When the game returns it restores the `getch` timeout, flushes pending keys, and clears the screen so no game graphics remain. The hooks are:

| Hook | What main.c does |
|---|---|
| `service` | Polls vision and moves the servos (`service()`) |
| `signal_ok` | True if a vision frame arrived in the last 500 ms |
| `get_curl` | Copies the latest five curl values |
| `enter` | Turns auto mode on (so the robot mirrors you) and switches to the fast servo ramp |
| `leave` | Restores the ramp, and turns auto mode off again if it was off before |
| `press(lane, down)` | Sets one finger's target to closed or open (used by demo mode) |
| `set_demo(on)` | Starts or stops demo control and opens every finger |

Passing hooks instead of calling main.c directly keeps the game independent of `main.c`'s internals.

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

## 5. The rhythm game (`rhythm.c`, `rhythm_logic.c`, `songs.c`)

A Piano Tiles style game hidden behind button `9`. There are five lanes, one per finger (thumb to pinky). Tiles fall toward a hit line, and you pull the matching finger as a tile reaches it. Each lane plays a note (C D E F G), so hitting the right tiles plays the melody.

### Three layers
| File | Knows about | Role |
|---|---|---|
| `rhythm_logic.c` | Nothing but C and its own structs | The rules: tiles, judging, scoring, lives, pull detection, pause clock, endless generator, demo timing |
| `songs.c` | `rhythm_logic.h` | Chart text format, the chart parser, the two songs, feeding a song into the game |
| `rhythm.c` | ncurses, `io.h` | The menu, drawing, key reading, the frame loop, and the glue to audio and the robot |

Splitting them lets `make test` check every rule without a terminal. All times in the logic layer are milliseconds on a **game clock**, not wall-clock time.

### Menu and modes
`rhythm_run()` opens the menu (Up/Down + Enter, or press a number), then `play()` runs one session until you press `Q`.
- **Endless:** random tiles forever. 3 lives, a missed tile costs one. The generator never uses the same lane twice in a row, starts with 700 ms between tiles and shrinks the gap by 8 ms per tile down to 300 ms.
- **Song:** a chart plays through once. No lives. It ends with a results screen (score, accuracy, best combo, grade).
- **Demo:** the game plays a song by itself and moves the robot's real fingers. Keys and vision are ignored for hits.

### Timing and judging
- A tile has a `hit_ms`, the game time when it should be on the hit line. Its position is `rl_tile_progress`: 0 when spawned, 1.0 on the line. A tile falls for `FALL_MS` (1800 ms), and tiles are created `FALL_MS + 300` ahead of time so none pop in late.
- `rl_pull(lane, now)` looks at the **earliest still-active tile in that lane**. Within 50 ms is **Perfect**, within 120 ms is **Good**, anything else is a **wrong pull** (it breaks the combo but costs no life).
- `rl_advance(now)` marks a tile **missed** once it is more than 120 ms late, then frees resolved tiles after 250 ms so the hit/miss flash can show.
- Score is 100 for Perfect and 50 for Good, times a combo multiplier of `1 + combo / 10`, capped at 5. Accuracy is `(perfects * 100 + goods * 60) / judged`, and the grade is S (95+), A (85+), B (70+), C (50+) or D.

### The game clock and pausing
`RlClock` turns real time into game time. It **stops while paused**, so tiles freeze in place and nothing is missed. It also ignores any single frame longer than 250 ms, so a stall (moving the window, a slow terminal) cannot make tiles jump. After a pause the game resumes from exactly where it was.

### Input
- **Keyboard:** `1`-`5` call `register_pull` directly. A terminal only reports key presses, which is all a pull needs.
- **Vision:** each frame, `vision_step` reads the five curl values (0-100) and passes them to `PullDetector`. A finger counts as **pulled** when curl reaches 60 and cannot fire again until curl falls below 35 (hysteresis, so a hand hovering near 50 does not retrigger). The detector **starts disarmed**, so a finger that is already curled when the game starts must open first.
- **Lost signal:** `SignalWatch` pauses the game with a NO SIGNAL banner if the camera feed drops, but **only for players who have used vision in this session**. A keyboard-only player never sees a vision signal, so they are never paused. When the signal returns the detector is reset and the game resumes.
- While the game is open, `enter` turns auto mode on so the robot hand mirrors your fingers.

### Songs and the chart format
A chart is plain text: space-separated tokens, a note letter plus its length in beats.
```
E1 E1 F1 G1 R0.5 G0.5 F2        R is a rest, the length defaults to 1
```
`C D E F G` map to lanes 0-4 (thumb to pinky). `song_parse` returns the notes with their start beat and rejects bad letters, non-positive lengths, junk after a number, or more than 128 notes. `song_beat_ms` converts beats to milliseconds from the song's BPM. `SongPlayer` spawns each note when it falls inside the lookahead window, so the 64-slot tile table never overflows. Both melodies (Ode to Joy at 90 BPM, Mary Had a Little Lamb at 100 BPM) are public domain and fit in those five notes. To add a song, add a `Song` entry with a name, BPM and chart string in `songs.c`, and `make test` will check it is sorted, in range and at least 250 ms between notes.

### Demo mode
A real servo needs time to move, so the finger must start closing **before** the tile is due.
1. Every frame `rl_servo_due` checks each lane: is its next tile due within `SERVO_LEAD_MS` (120 ms) and not already pressed for? If so, `press(lane, 1)` closes the finger and the tile's time is remembered so it only fires once.
2. After `PRESS_MS` (160 ms) `demo_release` opens the finger again. This runs every frame, even while paused, so a finger can never be left closed.
3. At the exact hit time `rl_autoplay` scores the tile as Perfect, and the game plays the note and flashes the lane as if a player had hit it.
4. `set_demo(1)` stops vision from driving the fingers, and the ramp is fast (30 degrees per 20 ms tick) while the game is open. Real servos still have a top speed, so very fast songs may lag behind the music. If that happens, lower the BPM or add a slower chart.

### Sound
`register_pull` plays the lane's note on a hit, and a short buzz on a wrong pull or a missed tile. See the audio section of the `io.c` chapter. `tools/gen_sounds.py` creates the WAV files (a soft sine with a quieter octave, fast attack and smooth decay). You can replace them with your own 16-bit WAVs using the same names.

### Rendering
Everything is redrawn each frame. `compute_layout` sizes the lanes to the terminal (up to 12 columns each, at least 6, and at least 12 rows; smaller terminals show a message and pause the game). Tiles are colored blocks, one color per lane. Hit tiles flash PERFECT or GOOD on the line, and missed tiles turn grey and keep falling. Color pairs 6-14 are used here (`main.c` uses 1-5). High scores are kept per menu item until the program closes, and the demo does not count.

### Tests
`make test` runs `tests/test_rhythm.c`. It covers the judging windows and their exact edges, lanes, combo and score multipliers, lives and game over, tile lifecycle, the pull detector, the signal watch, the pause clock, endless generation, the chart parser, every song played through by the autoplayer (all Perfect, none missed), and the demo servo schedule. `make audio-smoke` plays every sound once on a machine with an audio device.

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

The sketch drives the servos through a **PCA9685** servo driver board over I2C, using the Adafruit PWM Servo Driver library (which also needs Adafruit BusIO). The Arduino only sends I2C commands, and the board generates the five servo pulses.

- `CHANNELS = {0, 1, 2, 3, 4}` are the PCA9685 channels in finger order (thumb to pinky). Change these to match where you plugged the servos in.
- `PULSE_MIN_US` / `PULSE_MAX_US` (500 and 2500) are the pulse widths for 0 and 180 degrees. Many hobby servos are happier at about 600 to 2400. If a servo hums or strains at an end of its travel, narrow the range.
- `setAngle(finger, angle)` maps the angle onto that pulse range with `map()` and calls `pwm.writeMicroseconds(channel, us)`.
- `setup()` opens serial at 115200, starts the board with `pwm.begin()`, sets the 50 Hz servo frequency and the 27 MHz oscillator value, then writes angle 0 to every finger so the hand starts open. The board's I2C address is `0x40`. Change it if you have soldered the address jumpers.
- `loop()` reads one byte at a time into a 48-byte line buffer. On `\n` it calls `applyLine`; `\r` is ignored; on overflow the buffer resets to resync. This receive code is the same as before the PCA9685 change.
- `applyLine` requires the `S ` prefix and reads five numbers with `strtol`. If any number is missing the **entire line is ignored**, so a corrupted line never moves just some of the servos. Each angle is `constrain`ed to 0-180 and passed to `setAngle`.

Hardware notes: five servos can draw several amps under load. Power them through the board's V+ terminal from an external 5 V supply, never from the Arduino's 5 V pin. Connect that supply's ground to the Arduino's ground, otherwise the signal has no reference and servos will jitter. A large capacitor (about 1000 uF) across the V+ rail helps with brownouts. Wire the board's VCC and GND to the Arduino for logic power, and SDA and SCL to the Arduino's SDA and SCL (A4 and A5 on an Uno or Nano).

---

## 8. `Makefile`

- Detects ncurses with `pkg-config`, preferring `ncursesw`. If `pkg-config` finds nothing it falls back to `-I/mingw64/include/ncurses -lncursesw`.
- `main.o` and `rhythm.o` get the ncurses flags. `io.o` does not, because it includes `windows.h` and must not see ncurses headers. `rhythm_logic.o` and `songs.o` are plain C and get no special flags.
- The link line adds `-lws2_32` (Winsock), `-lwinmm` (sound) and `-lm` (math).
- `make test` builds `tests/test_rhythm.exe` from the test file plus `rhythm_logic.c` and `songs.c`, and runs it. It needs no terminal and no hardware.
- `make audio-smoke` builds and runs `tests/audio_smoke.c`, which loads the WAV files and plays each sound once.
- `make clean` removes the objects, the executable and the test programs.

---

## 9. How a toggle press travels end to end

1. You press `3`. `main()` calls `toggle_finger(2)`, which sets `tgt[2]` to the closed angle (150).
2. Every 20 ms `tick()` moves `cur[2]` 4 degrees closer and sends `S ...` if the integer angle changed.
3. `serial_send_angles` writes the line through `WriteFile`.
4. The Arduino assembles the line in `loop()`, parses it in `applyLine`, and calls `setAngle(2, angle)`, which sends the pulse width to PCA9685 channel 2 over I2C.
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
| Servos on different PCA9685 channels | `CHANNELS` (`.ino`) |
| Servo hums or doesn't reach its full travel | `PULSE_MIN_US` / `PULSE_MAX_US` (`.ino`) |
| `Adafruit_I2CDevice.h: No such file` when compiling | Install the **Adafruit BusIO** library from the Arduino Library Manager |
| Different TCP port | Second argument to `handgui.exe` and `--port` in Python |
| Rhythm game too hard or easy | `FALL_MS` in `rhythm.c`, the judging windows `RL_PERFECT_MS` / `RL_GOOD_MS` and `RL_PULL_HIGH` / `RL_PULL_LOW` in `rhythm_logic.h`, the endless gap constants in `rhythm_logic.c` |
| Add a rhythm song | Add a `Song` entry (name, BPM, chart text) in `songs.c`, then run `make test` |
| Robot lags behind in demo mode | Lower the song's BPM, or raise `GAME_STEP_DEG` (`gui/main.c`) if your servos can take it |
| Change the game sounds | Edit `tools/gen_sounds.py` and run it, or drop in your own `lane0.wav` to `lane4.wav` and `miss.wav` |
