# Robot Hand

Five hobby servos on an Arduino, an ncurses GUI in C, and MediaPipe hand tracking in Python.

```
webcam -> vision/hand_vision.py --TCP 127.0.0.1:5005--> gui/handgui.exe --COM port--> Arduino -> 5 servos
```

The C program owns the COM port. Python only talks to the C GUI.

## 1. Firmware
The servos are driven by a PCA9685 16-channel servo driver over I2C.

1. In the Arduino IDE open Tools > Manage Libraries and install **Adafruit PWM Servo Driver Library** and **Adafruit BusIO**. If you only install the first one, compiling fails with `Adafruit_I2CDevice.h: No such file`.
2. Open `firmware/hand_servos/hand_servos.ino` and upload it.

Wiring:
- Servos plug into PCA9685 channels 0-4: thumb 0, index 1, middle 2, ring 3, pinky 4.
- Arduino 5V to the board's VCC, GND to GND, SDA to SDA and SCL to SCL (A4 and A5 on an Uno or Nano).
- Power the servos through the board's V+ terminal from an external 5 V supply, and join that supply's GND to the Arduino GND.

## 2. GUI (MSYS2 MINGW64 shell)
```
pacman -S --needed mingw-w64-x86_64-gcc mingw-w64-x86_64-ncurses mingw-w64-x86_64-pkg-config make
make
gui/handgui.exe COM3        # your Arduino port; omit COM3 for simulation mode
//

cd /c/Users/marco/Desktop/startup/code/robotHand
make
gui/handgui.exe COM3
```
Close the Arduino Serial Monitor first, since only one program can hold the port.

Controls: `1`-`5` toggle a finger, `6` or `A` auto mode, arrows select and nudge
(UP closes, DOWN opens), `SPACE` toggles the selected finger, mouse clicks on buttons work if the terminal supports it, `Q` quits.
In auto mode the toggles are disabled. If vision drops for 500 ms the servos hold their last angle and the GUI shows NO SIGNAL.
Press `9` (or click the SECRET button) for a surprise: see "Secret game" below.

## 3. Vision (needs Python 3.9-3.12, not 3.13/3.14)
```
py -3.12 -m venv .venv                       # once, from the project root
.\.venv\Scripts\python.exe -m pip install -r vision/requirements.txt
.\.venv\Scripts\python.exe vision/hand_vision.py    # --camera 1, --no-preview, --alpha 0.3 are available
```
Start the GUI first (the vision script reconnects automatically either way), then press `6` in the GUI.

## Secret game: finger rhythm
Press `9` in the GUI. Five lanes, one per finger (thumb to pinky), and tiles fall toward a line. Pull the matching finger as a tile reaches it. Each lane plays a note, so the right hits play the melody.

| Menu item | What it is |
|---|---|
| Endless | Random tiles that speed up. 3 lives. |
| Song: Ode to Joy / Mary Had a Little Lamb | A full song with a results screen and grade |
| Demo: robot plays ... | The robot hand plays the song by itself (no input needed) |

- **With the camera:** start `hand_vision.py` and just curl your fingers. The robot hand mirrors you as you play. If the camera loses you the game pauses with NO SIGNAL.
- **With the keyboard:** keys `1`-`5` hit the lanes. `P` pauses, `R` retries, `Q` goes back.
- **Sound:** the WAV files live in `assets/sounds/`. To recreate them run `python tools/gen_sounds.py`. Without them the game is silent.
- **Real servos:** the hand moves faster while the game is open. Servos have a top speed, so if the fingers lag in a demo, try a slower song.

## Tests
```
make test           # game rules, song charts, demo timing (no terminal or hardware needed)
make audio-smoke    # plays each game sound once (needs an audio device)
```

## Tuning
- `gui/main.c`: `OPEN_ANGLE` / `CLOSED_ANGLE` per finger (swap values to reverse a servo), `MAX_STEP_DEG` for speed, `GAME_STEP_DEG` for speed during the game.
- `vision/hand_vision.py`: `ANGLE_RANGE` per finger if curl never reaches 0 or 100.
- `gui/rhythm.c` and `gui/rhythm_logic.h`: fall speed, timing windows and the pull thresholds. Songs live in `gui/songs.c`.

More detail on every file is in `CODE_GUIDE.md`.
