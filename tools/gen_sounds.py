"""Generates the rhythm game's sound files into assets/sounds/.

One note per lane (C4 D4 E4 F4 G4, thumb to pinky) plus a short miss buzz.
Uses only the Python standard library. Replace the WAV files with your own
if you like; the game just needs the same file names (16-bit PCM WAV).

    python tools/gen_sounds.py
"""
import math
import os
import struct
import wave

RATE = 22050
OUT_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "assets", "sounds")

NOTES = {            # lane index -> frequency in Hz
    0: 261.63,       # C4  thumb
    1: 293.66,       # D4  index
    2: 329.63,       # E4  middle
    3: 349.23,       # F4  ring
    4: 392.00,       # G4  pinky
}


def write_wav(name, samples):
    path = os.path.join(OUT_DIR, name)
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(b"".join(struct.pack("<h", int(max(-1.0, min(1.0, s)) * 32767)) for s in samples))
    return path


def tone(freq, seconds=0.45, volume=0.6):
    """A soft plucked tone: sine plus a quieter octave, fast attack, smooth decay."""
    n = int(RATE * seconds)
    out = []
    for i in range(n):
        t = i / RATE
        attack = min(1.0, t / 0.005)                     # 5 ms fade-in avoids a click
        decay = math.exp(-5.0 * t / seconds)
        release = min(1.0, (seconds - t) / 0.03)         # 30 ms fade-out at the end
        wave_ = math.sin(2 * math.pi * freq * t) + 0.3 * math.sin(2 * math.pi * 2 * freq * t)
        out.append(volume * attack * decay * release * wave_ / 1.3)
    return out


def buzz(seconds=0.18, volume=0.35):
    """A low, rough sound for misses."""
    n = int(RATE * seconds)
    out = []
    for i in range(n):
        t = i / RATE
        env = min(1.0, t / 0.004) * min(1.0, (seconds - t) / 0.04)
        square = 1.0 if math.sin(2 * math.pi * 95 * t) >= 0 else -1.0
        out.append(volume * env * square * 0.6)
    return out


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    for lane, freq in NOTES.items():
        print("wrote", write_wav(f"lane{lane}.wav", tone(freq)))
    print("wrote", write_wav("miss.wav", buzz()))


if __name__ == "__main__":
    main()
