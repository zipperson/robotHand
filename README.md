# Robot Hand

Five hobby servos on an Arduino, an ncurses GUI in C, and MediaPipe hand tracking in Python.

```
webcam -> vision/hand_vision.py --TCP 127.0.0.1:5005--> gui/handgui.exe --COM port--> Arduino -> 5 servos
```

The C program owns the COM port. Python only talks to the C GUI.

## 1. Firmware
Open `firmware/hand_servos/hand_servos.ino` in the Arduino IDE and upload it.
Servo signal pins: thumb 3, index 5, middle 6, ring 9, pinky 10.
Power the servos from an external 5 V supply and join its GND to the Arduino GND.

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
Press `9` (or click the SECRET button) for a surprise. In the game, arrows or WASD move, `SPACE` fires, `H` is hyperspace, `P` pauses, `Q` returns. The hand keeps tracking while you play.
In auto mode the toggles are disabled. If vision drops for 500 ms the servos hold their last angle and the GUI shows NO SIGNAL.

## 3. Vision (needs Python 3.9-3.12, not 3.13/3.14)
```
py -3.12 -m venv .venv                       # once, from the project root
.\.venv\Scripts\python.exe -m pip install -r vision/requirements.txt
.\.venv\Scripts\python.exe vision/hand_vision.py    # --camera 1, --no-preview, --alpha 0.3 are available
```
Start the GUI first (the vision script reconnects automatically either way), then press `6` in the GUI.

## Tuning
- `gui/main.c`: `OPEN_ANGLE` / `CLOSED_ANGLE` per finger (swap values to reverse a servo), `MAX_STEP_DEG` for speed.
- `vision/hand_vision.py`: `ANGLE_RANGE` per finger if curl never reaches 0 or 100.
