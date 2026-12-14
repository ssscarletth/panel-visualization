#include <Arduino.h>
#include <esp_random.h>
#include "score_map.h"

const uint8_t upPins[] = {10, 12, 6};
const uint8_t downPins[] = {9, 11, 5};
const uint8_t sensors[] = {2, 3, 4};
const char* names[] = {"Lookback", "Intervention", "Filtering"};
// Trial cutoff positions for coasting near each installed mechanical stop.
const int top[] = {140, 85, 95};
const int bottom[] = {3425, 3900, 3820};
bool ready = true;

int driveDuty(int i, bool up, int distance) {
  if (i == 0 && !up) return 128 + min(distance, 800) * 25 / 800;
  if (i == 1) return 153 + 13 * constrain(distance - 300, 0, 500) / 500;
  return 153;
}

int readPosition(int i) {
  int sum = 0;
  for (int n = 0; n < 8; ++n) sum += analogRead(sensors[i]);
  return sum / 8;
}

void stopAll() {
  for (int i = 0; i < 3; ++i) {
    ledcWrite(upPins[i], 0);
    ledcWrite(downPins[i], 0);
  }
}

const int steps[] = {4, 3, 3};
struct Axis {
  int level = -1;
  int target, direction, previous;
  unsigned long began, progressed, waitUntil;
  bool moving = false;
  bool approaching = false;
  int corrections = 0;
};
Axis axes[3];
enum class FollowMode { WaitForMain, Following, Stopped };
void disarm(FollowMode nextMode);
void startFollowing();
FollowMode followMode = FollowMode::WaitForMain;
bool mainMovedOnce = false;
int lastRaw = -100;
unsigned long nextSample = 0;
Mix selected = {};
int targetScore = -1;
int pendingScore = -1;
unsigned long lastInput = 0;
bool shufflePending = false;
MixHistory history;
const unsigned long settleMs = 500;
bool buttonRaw = HIGH, buttonStable = HIGH;
unsigned long buttonChanged = 0;

void setLevel(int i, int level, unsigned long now) {
  Axis &a = axes[i];
  if (level == a.level) return;
  ledcWrite(upPins[i], 0);
  ledcWrite(downPins[i], 0);
  a = Axis{};
  a.level = level;
  a.target = level == 0 ? top[i] : level == steps[i] ? bottom[i] :
             (4095 * level + steps[i] / 2) / steps[i];
  a.approaching = true;
  a.waitUntil = now + 15;
}

void applyMix(Mix mix, unsigned long now) {
  history.remember(mix);
  selected = mix;
  for (int i = 0; i < 3; ++i) setLevel(i, mix.level[i], now);
  Serial.printf("Target=%d total=%d levels=%d,%d,%d\n", targetScore, mixScore(mix),
                mix.level[0]+1, mix.level[1]+1, mix.level[2]+1);
}

void pollButton(unsigned long now) {
  bool reading = digitalRead(A3);
  if (reading != buttonRaw) { buttonRaw = reading; buttonChanged = now; }
  if (reading == buttonStable || now - buttonChanged < 30) return;
  buttonStable = reading;
  if (!reading && ready && followMode == FollowMode::WaitForMain) startFollowing();
  if (followMode == FollowMode::Following && !reading) {
    shufflePending = true;
    lastInput = now;
  }
}

void disarm(FollowMode nextMode) {
  stopAll();
  followMode = nextMode;
  lastRaw = -100;
  mainMovedOnce = false;
  for (auto &a : axes) a = Axis{};
}

void startFollowing() {
  for (int i = 0; i < 3; ++i) selected.level[i] = (readPosition(i) * steps[i] + 2047) / 4095;
  shufflePending = false;
  history = MixHistory{};
  history.remember(selected);
  pendingScore = -1;
  targetScore = -1;
  followMode = FollowMode::Following;
  lastRaw = -100;
}

void tickAxis(int i, unsigned long now) {
  Axis &a = axes[i];
  if (!a.approaching || (long)(now - a.waitUntil) < 0) return;
  int here = readPosition(i);
  bool interior = a.level > 0 && a.level < steps[i];
  if (!a.moving) {
    int error = a.target - here;
    if ((interior && abs(error) <= 100) || (a.level == 0 && error >= 0) ||
        (a.level == steps[i] && error <= 0)) { a.approaching = false; return; }
    int direction = error > 0 ? 1 : -1;
    if (a.corrections > 0 && direction != a.direction) {
      a.approaching = false;
      return;
    }
    a.direction = direction;
    a.began = a.progressed = now;
    a.previous = here;
    a.moving = true;
  }
  bool up = a.direction < 0;
  int pin = up ? upPins[i] : downPins[i];
  int distance = a.direction * (a.target - here);
  if (distance <= (interior ? 60 : 0)) {
    ledcWrite(pin, 0);
    a.moving = false;
    if (interior && a.corrections++ < 2) a.waitUntil = now + 65;
    else a.approaching = false;
    return;
  }
  int delta = a.direction * (here - a.previous);
  if (delta >= 15) { a.progressed = now; a.previous = here; }
  if (delta < -100 || now - a.progressed > 150 || now - a.began > 1200) {
    // No progress can also mean USB is on while the motor supply is off.
    // Wait for a fresh main gesture; never retry just because time has passed.
    bool stalled = now - a.progressed > 150 && delta >= -100 && now - a.began <= 1200;
    disarm(stalled ? FollowMode::WaitForMain : FollowMode::Stopped);
    Serial.printf("Stopped: %s ADC=%d\n", names[i], here);
    return;
  }
  int duty = driveDuty(i, up, distance);
  if (!interior) {
    // Keep enough torque to approach, then coast as soon as the cutoff is reached.
    int lowerLimit = i == 0 ? 128 : 140;
    if (up) lowerLimit = i == 0 ? 140 : 145;
    int cap = lowerLimit + (166 - lowerLimit) * min(distance, 900) / 900;
    duty = min(duty, cap);
  }
  if (interior && distance < 320) duty = min(duty, 140);
  ledcWrite(pin, duty);
}

void setup() {
  for (int i = 0; i < 3; ++i) {
    for (uint8_t pin : {upPins[i], downPins[i]}) {
      pinMode(pin, OUTPUT);
      digitalWrite(pin, LOW);
      if (!ledcAttach(pin, 1000, 8)) ready = false;
    }
  }
  pinMode(A3, INPUT_PULLUP);
  buttonRaw = buttonStable = digitalRead(A3);
  analogReadResolution(12);
  analogSetPinAttenuation(A0, ADC_11db);
  Serial.begin(115200);
}

void loop() {
  unsigned long now = millis();
  int command = Serial.read();
  if (command == 'x') disarm(FollowMode::Stopped);
  if (command == 'a' && ready && followMode != FollowMode::Following) startFollowing();
  if ((long)(now - nextSample) >= 0) {
    nextSample = now + 50;
    int sum = 0;
    for (int n = 0; n < 16; ++n) sum += analogRead(A0);
    int raw = sum / 16;
    Serial.printf("A0=%d  position=%d%%\n", raw, raw * 100 / 4095);
    if (ready && followMode == FollowMode::WaitForMain) {
      if (lastRaw < 0) lastRaw = raw;
      // Two samples beyond ~2% of travel distinguish a gesture from ADC jitter.
      bool moved = abs(raw - lastRaw) >= 80;
      if (moved && mainMovedOnce) startFollowing();
      mainMovedOnce = moved;
    }
    if (followMode == FollowMode::Following && (raw <= 12 || raw >= 4083 || abs(raw - lastRaw) >= 24)) {
      lastRaw = raw;
      int score = raw <= 12 ? 70 : raw >= 4083 ? 300 : 370 - lround(300 - 230.0 * raw / 4095);
      if (score != pendingScore) {
        pendingScore = score;
        lastInput = now;
      }
    }
  }
  pollButton(now);
  if (followMode == FollowMode::Following && pendingScore >= 0 && (shufflePending || pendingScore != targetScore) &&
      now - lastInput >= settleMs) {
    bool initial = targetScore < 0;
    targetScore = pendingScore;
    Mix next = shufflePending ? anotherMix(targetScore, selected, history, esp_random()) :
                                nearestMix(targetScore, selected, !initial);
    applyMix(next, now);
    if (shufflePending) Serial.println("Button=TryAnother");
    shufflePending = false;
  }
  for (int i = 0; followMode == FollowMode::Following && i < 3; ++i) tickAxis(i, now);
  delay(1);
}
