// Robot hand firmware using a PCA9685 servo driver over I2C.
// Input: "S a b c d e\n", angles 0..180, order: thumb, index, middle, ring, pinky.
#include <Wire.h>
#include <Adafruit_PWMServoDriver.h>

const uint8_t NUM_FINGERS = 5;
const uint8_t CHANNELS[NUM_FINGERS] = {0, 1, 2, 3, 4};
const long BAUD = 115200;

// Pulse range in microseconds. Tune per servo if the ends buzz or don't reach full travel.
const int PULSE_MIN_US = 500;
const int PULSE_MAX_US = 2500;

Adafruit_PWMServoDriver pwm = Adafruit_PWMServoDriver(0x40);
char line[48];
uint8_t lineLen = 0;

void setAngle(uint8_t finger, int angle) {
  long us = map(angle, 0, 180, PULSE_MIN_US, PULSE_MAX_US);
  pwm.writeMicroseconds(CHANNELS[finger], us);
}

void applyLine(const char *s) {
  if (s[0] != 'S' || s[1] != ' ') return;
  int v[NUM_FINGERS];
  const char *p = s + 2;
  for (uint8_t i = 0; i < NUM_FINGERS; i++) {
    char *end;
    long x = strtol(p, &end, 10);
    if (end == p) return;            // malformed, ignore whole line
    v[i] = constrain(x, 0, 180);
    p = end;
  }
  for (uint8_t i = 0; i < NUM_FINGERS; i++) setAngle(i, v[i]);
}

void setup() {
  Serial.begin(BAUD);
  pwm.begin();
  pwm.setOscillatorFrequency(27000000);
  pwm.setPWMFreq(50);                // standard analog servo frequency
  delay(10);
  for (uint8_t i = 0; i < NUM_FINGERS; i++) setAngle(i, 0);  // start open
}

void loop() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n') {
      line[lineLen] = '\0';
      applyLine(line);
      lineLen = 0;
    } else if (c != '\r') {
      if (lineLen < sizeof(line) - 1) line[lineLen++] = c;
      else lineLen = 0;              // overflow, resync
    }
  }
}
