// The Aura Thinker: full firmware.
//
// Idle -> Notice (someone within 40 cm) -> Pondering (they hold the orb for 8 s)
// -> Reveal (aura colour in the orb, chime, aura name + fortune on the LCD).
//
// Three readings, each sorted low / medium / high, pick one of 27 auras:
//   warmth     = how much a breath warms the orb's thermistor (peak during the reading)
//   steadiness = how much the orb shakes (accelerometer jitter)
//   devotion   = how close the person leans in (ultrasonic)
//
// TUNING: every threshold is in the "Tuning" block below. Each reading prints a
// line on Serial (115200 baud) with the raw numbers, so a few test readings
// tell you where to put the boundaries. Send 'v' to stream live sensor values.
//
// Pins follow BUILD.md and the shield PCB. Same helpers as auracle_test.ino.

#include <Wire.h>
#include <LiquidCrystal.h>
#include <avr/pgmspace.h>

// Types used in function signatures go first: the Arduino IDE writes its own
// function prototypes above the first function, so these must exist by then.
struct Note { unsigned int hz; unsigned int ms; };
enum ImuType { IMU_NONE, IMU_MPU6050, IMU_QMI8658 };
enum State { IDLE, NOTICE, PONDER, REVEAL, DONE };

// ================================================================ Tuning ===
const int   NOTICE_CM        = 40;    // someone closer than this wakes it up
const int   LEAVE_CM         = 70;    // farther than this counts as "walked away"
const unsigned long READING_MS = 8000; // length of the pondering stage

// Warmth: peak temperature rise (°C) while the visitor breathes on the thermistor bead.
const float WARM_MILD        = 0.35;  // rise >= this -> mild
const float WARM_FIERY       = 1.20;  // rise >= this -> fiery
// Steadiness: mean change in |acceleration| between 10 ms samples, in mg.
const int   JIT_WAVERING     = 10;    // jitter >= this -> wavering
const int   JIT_RESTLESS     = 25;    // jitter >= this -> restless
// Devotion: average distance (cm) while pondering. The sensor sees the torso, so holding
// the orb reads 30-43 cm whatever the face does (9 readings, 2026-12-09).
const int   DEVOTED_CM       = 36;    // closer than this -> devoted
const int   CURIOUS_CM       = 39;    // closer than this -> curious, else distant
// Orb pick-up / set-down detection.
// Both must last LIFT_HOLD_MS: a bump or table vibration is over in well under that.
const int   LIFT_TILT_MG     = 250;   // |a - a_at_rest| above this = picked up
const int   LIFT_JIT_MG      = 60;    // or this much jitter
const unsigned long LIFT_HOLD_MS = 400;
const int   STILL_JIT_MG     = 6;     // below this for STILL_MS = set down
const unsigned long STILL_MS = 1500;
const unsigned long REVEAL_MIN_MS = 12000;  // fortune stays at least this long and one full scroll, then ends once the orb is set down
const unsigned long REVEAL_MAX_MS = 45000;  // ...or after this regardless
// "Reading complete" screen: waits for the visitor to step away before inviting the next one.
const unsigned long DONE_MIN_MS = 3000;
const unsigned long DONE_MAX_MS = 20000;    // fallback if someone lingers or the sensor sees a wall

// ================================================================== Pins ===
const byte PIN_TRIG = 2, PIN_ECHO = 4;
const byte PIN_R = 6, PIN_G = 5, PIN_B = 3;   // common-cathode RGB in the orb
const byte PIN_BUZZ = 9;                      // PN2222 base; Timer1 OC1A
const byte PIN_THERM = A0;                    // 5V -> NTC -> A0 -> 10k -> GND
LiquidCrystal lcd(12, 11, 10, 8, 7, A1);      // RS, E, D4, D5, D6, D7

// ============================================================== Fortunes ===
// Index = warmth * 9 + steadiness * 3 + devotion
//   warmth:     0 cool, 1 mild, 2 fiery
//   steadiness: 0 restless, 1 wavering, 2 serene
//   devotion:   0 distant, 1 curious, 2 devoted
// Stored in flash (PROGMEM): the UNO only has 2 KB of RAM.
const char F00[] PROGMEM = "Standing back won't help. The orb saw everything.";
const char F01[] PROGMEM = "Chat, they're cooked. Even the orb felt that.";
const char F02[] PROGMEM = "Why are you this close? You're still cooked.";
const char F03[] PROGMEM = "You loaded in but forgot to spawn a personality.";
const char F04[] PROGMEM = "You have 3 voice lines and one is 'fr'.";
const char F05[] PROGMEM = "Side quest unlocked: say hi to a classmate.";
const char F06[] PROGMEM = "Standing way back there. So mysterious. So alone.";
const char F07[] PROGMEM = "Too chill. Check if you have a pulse.";
const char F08[] PROGMEM = "You leaned in. Not very nonchalant of you.";
const char F09[] PROGMEM = "Pepe is staying over here. You seem stressed.";
const char F10[] PROGMEM = "One Canvas notification away from the villain arc.";
const char F11[] PROGMEM = "Put the orb down. Drink water. Do not hit send.";
const char F12[] PROGMEM = "Delulu from a safe distance is still delulu.";
const char F13[] PROGMEM = "You'll start it tonight. Sure you will, king.";
const char F14[] PROGMEM = "You leaned in like it likes you back. It's an orb.";
const char F15[] PROGMEM = "Locked in from the back row. Respect.";
const char F16[] PROGMEM = "Bro is locked in. Wrong assignment, but locked in.";
const char F17[] PROGMEM = "You're so locked in you forgot this is a toy.";
const char F18[] PROGMEM = "Panik. You're scared of a ball. It's 3D printed.";
const char F19[] PROGMEM = "Sweaty and shaking. Did you save before closing?";
const char F20[] PROGMEM = "Panik. The demo is live and so is the bug.";
const char F21[] PROGMEM = "Rizz detected, but the signal is weak from there.";
const char F22[] PROGMEM = "Your aura is 6-7. The orb did the hand thing.";
const char F23[] PROGMEM = "You could rizz an extension out of any professor.";
const char F24[] PROGMEM = "Main character, but filmed from really far away.";
const char F25[] PROGMEM = "It's over 9000. The orb is blushing.";
const char F26[] PROGMEM = "Max aura. Pepe has nothing left to teach you.";
const char *const FORTUNES[27] PROGMEM = {
  F00, F01, F02, F03, F04, F05, F06, F07, F08, F09, F10, F11, F12, F13,
  F14, F15, F16, F17, F18, F19, F20, F21, F22, F23, F24, F25, F26};

// Aura type and score, shown on LCD line 1. Index = warmth * 3 + steadiness.
// 16 characters at most: the width of the LCD.
const char AURA_NAMES[9][17] PROGMEM = {
  "COOKED -10000",     // cool, restless
  "NPC +0",            // cool, wavering
  "NONCHALANT +5000",  // cool, serene
  "CRASHOUT -7500",    // mild, restless
  "DELULU +1000",      // mild, wavering
  "LOCKED IN +6000",   // mild, serene
  "PANIK -4000",       // fiery, restless
  "RIZZLER +6700",     // fiery, wavering
  "MAIN CHAR +9001",   // fiery, serene
};
// Orb colour = warmth x devotion.
const byte COLOUR_RGB[3][3][3] = {
  {{0, 170, 150}, {0, 110, 255}, {50, 0, 255}},
  {{110, 170, 0}, {70, 255, 70}, {0, 255, 110}},
  {{255, 100, 0}, {255, 0, 80}, {255, 55, 25}}};

// ================================================================ Buzzer ===
// tone() would use Timer2 and stop PWM on D3 (the orb's blue). D9 is Timer1's
// output pin, so square waves come from Timer1 instead.
void buzzOff() {
  TCCR1A = 0;
  TCCR1B = 0;
  digitalWrite(PIN_BUZZ, LOW);
}

void buzz(unsigned int hz) {
  if (hz < 31) { buzzOff(); return; }
  TCCR1A = _BV(COM1A0);                 // toggle D9 on compare match
  TCCR1B = _BV(WGM12) | _BV(CS11);      // CTC, 16 MHz / 8
  OCR1A = (unsigned int)(1000000UL / hz) - 1;
  TCNT1 = 0;
}

// A tiny non-blocking sequencer: a list of {Hz, ms} steps (Hz 0 = silence).
const Note *seq = nullptr;
byte seqLen = 0, seqPos = 0;
bool seqLoop = false;
unsigned long seqAt = 0;
Note revealNotes[6];

void play(const Note *notes, byte n, bool loopIt) {
  seq = notes; seqLen = n; seqPos = 0; seqLoop = loopIt; seqAt = millis();
  buzz(seq[0].hz);
}

void stopSound() { seq = nullptr; buzzOff(); }

void updateSound() {
  if (!seq) return;
  if (millis() - seqAt < seq[seqPos].ms) return;
  seqAt = millis();
  if (++seqPos >= seqLen) {
    if (!seqLoop) { stopSound(); return; }
    seqPos = 0;
  }
  buzz(seq[seqPos].hz);
}

const Note CHIRP[] = {{880, 60}, {0, 40}, {1320, 90}};
const Note HUM[] = {{165, 90}, {0, 110}, {165, 90}, {0, 900}};   // a slow heartbeat
const Note GOODBYE[] = {{660, 90}, {0, 40}, {440, 140}};

// =============================================================== RGB LED ===
void orb(int r, int g, int b) {
  analogWrite(PIN_R, constrain(r, 0, 255));
  analogWrite(PIN_G, constrain(g, 0, 255));
  analogWrite(PIN_B, constrain(b, 0, 255));
}

// Hue 0-1535 around the colour wheel -> full-brightness RGB.
void hueToRgb(unsigned int h, int &r, int &g, int &b) {
  h %= 1536;
  byte x = h & 255;
  switch (h >> 8) {
    case 0: r = 255; g = x; b = 0; break;
    case 1: r = 255 - x; g = 255; b = 0; break;
    case 2: r = 0; g = 255; b = x; break;
    case 3: r = 0; g = 255 - x; b = 255; break;
    case 4: r = x; g = 0; b = 255; break;
    default: r = 255; g = 0; b = 255 - x; break;
  }
}

// =============================================================== Sensors ===
int readDistanceCm() {
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  unsigned long us = pulseIn(PIN_ECHO, HIGH, 25000UL);
  return us ? (int)(us / 58UL) : 999;
}

// Kit thermistor MF52D-103F-3950: 10 kΩ at 25 °C, B = 3950, on the high side.
float readCelsius() {
  long sum = 0;
  for (byte i = 0; i < 8; i++) sum += analogRead(PIN_THERM);
  float adc = sum / 8.0;
  if (adc < 2 || adc > 1021) return NAN;
  float rNtc = 10000.0 * (1023.0 / adc - 1.0);
  return 1.0 / (1.0 / 298.15 + log(rNtc / 10000.0) / 3950.0) - 273.15;
}

// GY-521 (MPU-6050) or QMI8658, whichever the kit shipped; both at ±4 g.
ImuType imuType = IMU_NONE;
byte imuAddr = 0;
byte imuWhoAmI = 0;

bool i2cRead(byte addr, byte reg, byte *buf, byte n) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(addr, n) != n) return false;
  for (byte i = 0; i < n; i++) buf[i] = Wire.read();
  return true;
}

void i2cWrite(byte addr, byte reg, byte val) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  Wire.write(val);
  Wire.endTransmission();
}

bool i2cPresent(byte addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

void imuBegin() {
  byte id;
  const byte mpuAddrs[] = {0x68, 0x69};
  for (byte a : mpuAddrs) {
    // Any InvenSense chip at 0x68/0x69 shares this accel register map: MPU-6050 (0x68),
    // MPU-6500 (0x70), MPU-9250 (0x71), MPU-9255 (0x73) and clones (0x72, 0x98, ...).
    if (i2cPresent(a) && i2cRead(a, 0x75, &id, 1)) {
      imuWhoAmI = id;
      imuType = IMU_MPU6050; imuAddr = a;
      i2cWrite(a, 0x6B, 0x00);   // wake
      i2cWrite(a, 0x1C, 0x08);   // ±4 g
      i2cWrite(a, 0x1A, 0x03);   // 44 Hz low-pass
      return;
    }
  }
  const byte qmiAddrs[] = {0x6B, 0x6A};
  for (byte a : qmiAddrs) {
    if (i2cPresent(a) && i2cRead(a, 0x00, &id, 1) && id == 0x05) {
      imuType = IMU_QMI8658; imuAddr = a;
      i2cWrite(a, 0x60, 0xB0);   // reset
      delay(20);
      i2cWrite(a, 0x02, 0x40);   // auto-increment, little endian
      i2cWrite(a, 0x03, 0x15);   // accel ±4 g, ~250 Hz
      i2cWrite(a, 0x08, 0x01);   // accel on
      delay(20);
      return;
    }
  }
}

bool imuRead(int &ax, int &ay, int &az) {
  byte b[6];
  long x, y, z;
  if (imuType == IMU_MPU6050) {
    if (!i2cRead(imuAddr, 0x3B, b, 6)) return false;
    x = (int16_t)(b[0] << 8 | b[1]); y = (int16_t)(b[2] << 8 | b[3]); z = (int16_t)(b[4] << 8 | b[5]);
  } else if (imuType == IMU_QMI8658) {
    if (!i2cRead(imuAddr, 0x35, b, 6)) return false;
    x = (int16_t)(b[1] << 8 | b[0]); y = (int16_t)(b[3] << 8 | b[2]); z = (int16_t)(b[5] << 8 | b[4]);
  } else {
    return false;
  }
  ax = x * 1000L / 8192; ay = y * 1000L / 8192; az = z * 1000L / 8192;
  return true;
}

// ---- motion tracking, updated every 10 ms ---------------------------------
int restX = 0, restY = 0, restZ = 1000;   // slowly-tracked "at rest" vector
long lastMag = -1;
int jitterEma = 0;        // smoothed jitter, mg (x1)
int tiltDev = 0;          // |a - rest|, mg
unsigned long stillSince = 0;
bool imuOk = false;
// accumulators for the current reading
unsigned long jitSum = 0, jitN = 0;

void updateMotion(bool trackRest) {
  int ax, ay, az;
  static byte fails = 0;
  imuOk = imuRead(ax, ay, az);
  if (!imuOk) {
    // A loose contact can leave the sensor silent; after 50 misses (~0.5 s) re-run its setup.
    if (imuType != IMU_NONE && ++fails >= 50) { fails = 0; imuBegin(); }
    return;
  }
  fails = 0;
  long mag = (long)sqrt((float)ax * ax + (float)ay * ay + (float)az * az);
  if (lastMag >= 0) {
    int d = (int)labs(mag - lastMag);
    jitterEma += (d - jitterEma) / 4;      // ~40 ms smoothing
    jitSum += d; jitN++;
  }
  lastMag = mag;
  if (trackRest) {                          // follow slow drift while it sits still
    restX += (ax - restX) / 16; restY += (ay - restY) / 16; restZ += (az - restZ) / 16;
  }
  long dx = ax - restX, dy = ay - restY, dz = az - restZ;
  tiltDev = (int)sqrt((float)(dx * dx + dy * dy + dz * dz));
  if (jitterEma > STILL_JIT_MG) stillSince = millis();
}

bool orbStill()  { return !imuOk || millis() - stillSince > STILL_MS; }
// Lifted = shaking, or tilted away from rest while still moving. A tilted orb
// that has gone still (set back down crooked) is not "lifted"; its new
// position becomes the rest position.
bool liftRaw() { return imuOk && (jitterEma > LIFT_JIT_MG || (tiltDev > LIFT_TILT_MG && !orbStill())); }
unsigned long liftSince = 0;   // when liftRaw() last became true (0 = not now)
bool orbLifted() { return liftSince && millis() - liftSince >= LIFT_HOLD_MS; }

// ================================================================== LCD ====
void lcdLine(byte row, const char *text) {
  char buf[17];
  snprintf(buf, sizeof buf, "%-16s", text);
  lcd.setCursor(0, row);
  lcd.print(buf);
}

// Scrolls a PROGMEM fortune across row 1.
const char *scrollText = nullptr;
int scrollPos = 0, scrollLen = 0;
unsigned long scrollAt = 0;
bool scrolledOnce = false;   // the whole fortune has gone past at least once

void startScroll(const char *pgm) {
  scrollText = pgm; scrollLen = strlen_P(pgm); scrollPos = -6; scrollAt = 0; scrolledOnce = false;
}

void updateScroll() {
  if (!scrollText || millis() - scrollAt < 320) return;
  scrollAt = millis();
  char buf[17];
  for (int i = 0; i < 16; i++) {
    int k = scrollPos + i;
    buf[i] = (k >= 0 && k < scrollLen) ? (char)pgm_read_byte(scrollText + k) : ' ';
  }
  buf[16] = 0;
  lcd.setCursor(0, 1);
  lcd.print(buf);
  if (++scrollPos > scrollLen + 4) { scrollPos = -14; scrolledOnce = true; }   // loop with a gap
}

// ================================================================ States ===
State state = IDLE;
unsigned long stateAt = 0;
int dist = 999;
unsigned long lastDistAt = 0, nearSince = 0, farSince = 0;

// reading results
float tStart = NAN, tPeak = NAN;   // warmest moment of the reading: breath heat fades fast
long distSum = 0; int distN = 0;   // echoes off the visitor (within LEAVE_CM)
int pings = 0;                     // all pings, including ones that missed the visitor
byte warmth = 1, steady = 1, devotion = 1;
char auraName[17];
bool liveStream = false;

void enter(State s) {
  state = s;
  stateAt = millis();
  scrollText = nullptr;
  switch (s) {
    case IDLE:
      lcdLine(0, "Seek your aura?");
      lcdLine(1, "Step closer...");
      break;
    case NOTICE:
      play(CHIRP, 3, false);
      lcdLine(0, "Hm? A visitor.");
      lcdLine(1, imuType == IMU_NONE ? "Hold the orb..." : "Pick up the orb");
      break;
    case PONDER:
      play(HUM, 4, true);
      lcdLine(0, "Breathe on me...");
      lcdLine(1, "");
      tStart = readCelsius();
      tPeak = tStart;
      distSum = 0; distN = 0; pings = 0;
      jitSum = 0; jitN = 0;
      break;
    case REVEAL:
      break;
    case DONE:
      play(GOODBYE, 3, false);
      lcdLine(0, "Reading complete");
      lcdLine(1, "Thank you! Next?");
      break;
  }
}

byte level(float v, float mid, float high) { return v >= high ? 2 : (v >= mid ? 1 : 0); }

void finishReading() {
  float rise = isnan(tStart) ? NAN : tPeak - tStart;
  // Jitter: from the accelerometer; without one, fall back to ultrasonic wobble.
  int jitter = jitN ? (int)(jitSum / jitN) : -1;
  int avgDist = distN ? (int)(distSum / distN) : 999;

  warmth   = isnan(rise) ? 1 : level(rise, WARM_MILD, WARM_FIERY);
  byte shake = jitter < 0 ? 1 : level(jitter, JIT_WAVERING, JIT_RESTLESS);  // 0 calm .. 2 shaky
  steady   = 2 - shake;                                   // 0 restless .. 2 serene
  devotion = avgDist < DEVOTED_CM ? 2 : (avgDist < CURIOUS_CM ? 1 : 0);

  strcpy_P(auraName, AURA_NAMES[warmth * 3 + steady]);

  Serial.print(F("READING rise_C=")); Serial.print(rise, 2);
  Serial.print(F(" jitter_mg=")); Serial.print(jitter);
  Serial.print(F(" avg_cm=")); Serial.print(avgDist);
  Serial.print(F(" hits=")); Serial.print(distN); Serial.print('/'); Serial.print(pings);
  Serial.print(F(" -> warmth=")); Serial.print(warmth);
  Serial.print(F(" steady=")); Serial.print(steady);
  Serial.print(F(" devotion=")); Serial.print(devotion);
  Serial.print(F("  ")); Serial.println(auraName);

  // Reveal chime: an arpeggio, higher for devoted, with a wobble for restless.
  unsigned int base = devotion == 2 ? 784 : (devotion == 1 ? 659 : 523);
  revealNotes[0] = {base, 140};
  revealNotes[1] = {(unsigned int)(base * 5UL / 4), 140};
  revealNotes[2] = {(unsigned int)(base * 3UL / 2), 140};
  revealNotes[3] = {steady == 0 ? (unsigned int)(base * 3UL / 2 + 40) : 0, steady == 0 ? 60 : 30};
  revealNotes[4] = {(unsigned int)(base * 2UL), 420};
  revealNotes[5] = {0, 10};
  enter(REVEAL);
  play(revealNotes, 6, false);
  lcdLine(0, auraName);
  lcdLine(1, "");
  startScroll((const char *)pgm_read_ptr(&FORTUNES[warmth * 9 + steady * 3 + devotion]));
}

// =============================================================== Animate ===
void animateOrb() {
  unsigned long t = millis();
  int r, g, b;
  switch (state) {
    case IDLE: {             // slow purple breathing
      float k = (1 - cos(t * 2 * PI / 4000.0)) / 2;
      orb(90 * k + 5, 0, 200 * k + 10);
      break;
    }
    case NOTICE: {           // brighter, faster breathing
      float k = (1 - cos(t * 2 * PI / 1500.0)) / 2;
      orb(150 * k + 40, 40 * k, 255 * k + 60);
      break;
    }
    case PONDER: {           // swirl round the colour wheel
      hueToRgb((t / 2) % 1536, r, g, b);
      orb(r, g, b);
      break;
    }
    case REVEAL: {
      const byte *c = COLOUR_RGB[warmth][devotion];
      float bright = devotion == 2 ? 1.0 : (devotion == 1 ? 0.75 : 0.45);
      if (steady == 0) bright *= 0.55 + random(45) / 100.0;                     // restless: flicker
      else if (steady == 1) bright *= 0.7 + 0.3 * (1 + sin(t * 2 * PI / 1800.0)) / 2;  // wavering: pulse
      orb(c[0] * bright, c[1] * bright, c[2] * bright);                          // serene: steady
      break;
    }
    case DONE: {             // the aura fades to a dim glow
      const byte *c = COLOUR_RGB[warmth][devotion];
      float k = max(0.08, 1.0 - (t - stateAt) / 3000.0);
      orb(c[0] * k, c[1] * k, c[2] * k);
      break;
    }
  }
}

// ================================================================= Setup ===
void setup() {
  Serial.begin(115200);
  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_R, OUTPUT); pinMode(PIN_G, OUTPUT); pinMode(PIN_B, OUTPUT);
  pinMode(PIN_BUZZ, OUTPUT); digitalWrite(PIN_BUZZ, LOW);
  randomSeed(analogRead(A2));

  lcd.begin(16, 2);
  lcdLine(0, "The Aura Thinker");
  lcdLine(1, "waking up...");

  Wire.begin();
  Wire.setClock(100000);       // conservative for the ~50 cm tether
  Wire.setWireTimeout(3000, true);
  imuBegin();
  Serial.println(F("\nThe Aura Thinker"));
  Serial.print(F("IMU: "));
  Serial.println(imuType == IMU_MPU6050 ? F("MPU-6050") : imuType == IMU_QMI8658 ? F("QMI8658") : F("none (pick-up detection off)"));
  Serial.print(F("Orb temperature: ")); Serial.println(readCelsius(), 1);
  Serial.println(F("Send 'v' to toggle live values."));

  // Learn the orb's resting orientation.
  for (int i = 0; i < 60; i++) { updateMotion(false); delay(10); }
  int ax, ay, az;
  if (imuRead(ax, ay, az)) { restX = ax; restY = ay; restZ = az; }
  delay(600);
  enter(IDLE);
}

// ================================================================== Loop ===
void loop() {
  static unsigned long motionAt = 0, liveAt = 0;
  unsigned long now = millis();

  if (Serial.available() && Serial.read() == 'v') liveStream = !liveStream;

  if (now - motionAt >= 10) {
    motionAt = now;
    updateMotion((state == IDLE || state == NOTICE || state == DONE) && orbStill());
    if (liftRaw()) { if (!liftSince) liftSince = now; } else liftSince = 0;
    if (state == PONDER) {
      // reading continues; the first 1.5 s include the pick-up itself, so drop it
      if (now - stateAt < 1500) { jitSum = 0; jitN = 0; }
    }
  }

  if (now - lastDistAt >= 70) {
    lastDistAt = now;
    dist = readDistanceCm();
    if (dist < NOTICE_CM) { if (!nearSince) nearSince = now; } else nearSince = 0;
    if (dist > LEAVE_CM) { if (!farSince) farSince = now; } else farSince = 0;
    if (state == PONDER) {
      pings++;
      // a ping that misses the visitor hits the wall behind; averaging it in reads "far"
      if (dist <= LEAVE_CM) { distSum += dist; distN++; }
    }
  }

  if (liveStream && now - liveAt >= 250) {
    liveAt = now;
    Serial.print(F("live dist=")); Serial.print(dist);
    Serial.print(F(" temp=")); Serial.print(readCelsius(), 2);
    Serial.print(F(" jitter=")); Serial.print(jitterEma);
    Serial.print(F(" tilt=")); Serial.print(tiltDev);
    Serial.print(F(" lifted=")); Serial.println(orbLifted());
  }

  switch (state) {
    case IDLE:
      if (nearSince && now - nearSince > 300) enter(NOTICE);
      else if (orbLifted()) enter(NOTICE);          // picked up without walking past the sensor
      break;

    case NOTICE:
      if (imuType == IMU_NONE ? now - stateAt > 3000 : orbLifted()) enter(PONDER);
      else if (farSince && now - farSince > 5000) enter(IDLE);
      else if (now - stateAt > 30000) enter(IDLE);
      break;

    case PONDER: {
      static unsigned long tempAt = 0;
      if (now - tempAt >= 100) {
        tempAt = now;
        float t = readCelsius();
        if (t > tPeak) tPeak = t;      // false if the reading is NAN
      }
      // progress bar on row 1 after the first second
      static byte lastBars = 255;
      unsigned long el = now - stateAt;
      byte bars = (byte)min(16UL, el * 16 / READING_MS);
      if (el > 1000 && bars != lastBars) {
        lastBars = bars;
        char buf[17];
        for (byte i = 0; i < 16; i++) buf[i] = i < bars ? (char)0xFF : '.';
        buf[16] = 0;
        lcd.setCursor(0, 1);
        lcd.print(buf);
      }
      if (el >= READING_MS) { lastBars = 255; finishReading(); }
      break;
    }

    case REVEAL: {
      unsigned long el = now - stateAt;
      updateScroll();
      if ((el > REVEAL_MIN_MS && scrolledOnce && orbStill()) || el > REVEAL_MAX_MS) enter(DONE);
      break;
    }

    case DONE: {
      unsigned long el = now - stateAt;
      bool gone = farSince && now - farSince > 2000;
      if ((el > DONE_MIN_MS && gone && orbStill()) || el > DONE_MAX_MS) {
        // re-learn the resting orientation now that the orb is back in its cradle
        int ax, ay, az;
        if (imuRead(ax, ay, az)) { restX = ax; restY = ay; restZ = az; }
        liftSince = 0;
        enter(IDLE);
      }
      break;
    }
  }

  updateSound();
  animateOrb();
}
