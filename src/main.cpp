#include <Arduino.h>
#include <SPI.h>
#include <AudioFileSourcePROGMEM.h>
#include <AudioGeneratorMP3.h>
#include <AudioOutputI2S.h>
#include <MFRC522.h>

#include "crossing_mp3.h"

// Experiment 5a: gate open alarm.
//
// Gate magnet: one 49E Hall sensor. Gate closed = magnet near.
// Gate open (magnet leaves) without an Octopus key tap = alarm.
// Alarm = three LEDs on three pins + looping error clip.
// Octopus (RC522) tap arms a quiet open: magnet may leave with no alarm.
// Closing the gate again clears alarm and clears the key arm.
//
// 49E (3.3V only):
//   VCC -> 3V3, GND -> black G, OUT -> yellow 34.
// Boot with the magnet away so idle calibration is clean. Then close the
// gate so the magnet sits near the sensor.
//
// Three 5V LEDs with built-in resistors. Red wire to the GPIO yellow pin,
// black wire to black G. Never wire an LED to a red 5V pin.
//   LED1 -> yellow 18, LED2 -> yellow 13, LED3 -> yellow 4.
//
// MAX98357A: LRC -> yellow 33, BCLK -> yellow 25, DIN -> yellow 26.
// VIN -> red 5V, GND -> black G. Leave GAIN and SD empty.
//
// RC522, 3.3V only. Do not use a red 5V pin.
//   3.3V -> 3V3, GND -> black G, RST -> yellow 16, SDA -> yellow 5,
//   SCK -> yellow 17, MOSI -> yellow 23, MISO -> yellow 19. IRQ empty.

static constexpr int kLed1Pin = 18;
static constexpr int kLed2Pin = 13;
static constexpr int kLed3Pin = 4;
static constexpr int kHallPin = 34;

static constexpr int kAdcMax = 4095;
static constexpr int kAdcFullScaleMv = 3300;
static constexpr int kDeltaMv = 250;
static constexpr uint32_t kScanMs = 200;
static constexpr int kSamples = 8;
static constexpr int kCalRounds = 16;
static constexpr int kLeaveHoldScans = 2;

static constexpr int kLrcPin = 33;
static constexpr int kBclkPin = 25;
static constexpr int kDinPin = 26;

static constexpr int kRfidSsPin = 5;
static constexpr int kRfidRstPin = 16;
static constexpr int kRfidSckPin = 17;
static constexpr int kRfidMosiPin = 23;
static constexpr int kRfidMisoPin = 19;
static constexpr uint32_t kCardGoneMs = 800;
static constexpr uint32_t kCardPollMs = 40;

enum class Clip : uint8_t { None, Alarm, Octopus };

class HeldOutput : public AudioOutputI2S {
 public:
  HeldOutput() : AudioOutputI2S(0, EXTERNAL_I2S, 32, APLL_DISABLE) {}

  bool stop() override {
    return i2sOn;
  }
};

static int gIdleMv = 0;
static bool gMagnetNear = false;
static bool gWasNear = false;
static int gLeaveMiss = 0;
static bool gArmedKey = false;
static bool gAlarm = false;

static HeldOutput *gOut = nullptr;
static AudioFileSourcePROGMEM *gFile = nullptr;
static AudioGeneratorMP3 *gMp3 = nullptr;
static bool gSoundOn = false;
static Clip gClip = Clip::None;
static uint32_t gNextStartMs = 0;

static MFRC522 gRfid(kRfidSsPin, kRfidRstPin);
static bool gRfidOk = false;
static bool gCardHeld = false;
static uint32_t gLastCardMs = 0;

static void feedAudio() {
  if (gMp3 != nullptr && gMp3->isRunning()) {
    gMp3->loop();
  }
}

static int readHallMv() {
  feedAudio();
  analogRead(kHallPin);
  long sum = 0;
  for (int i = 0; i < kSamples; ++i) {
    sum += analogRead(kHallPin);
    delayMicroseconds(80);
  }
  return static_cast<int>((sum / kSamples) * kAdcFullScaleMv / kAdcMax);
}

static void calibrateIdle() {
  long sum = 0;
  for (int round = 0; round < kCalRounds; ++round) {
    sum += readHallMv();
  }
  gIdleMv = static_cast<int>(sum / kCalRounds);
}

static void writeLeds(bool on) {
  const int level = on ? HIGH : LOW;
  digitalWrite(kLed1Pin, level);
  digitalWrite(kLed2Pin, level);
  digitalWrite(kLed3Pin, level);
}

static void initSound() {
  gOut = new HeldOutput();
  gFile = new AudioFileSourcePROGMEM(kErrorMp3, kErrorMp3Len);
  const int bytes = AudioGeneratorMP3::preAllocSize();
  void *space = malloc(bytes);
  gMp3 = new AudioGeneratorMP3(space, bytes);
  if (!gOut || !gFile || !gMp3 || space == nullptr) {
    Serial.println("sound alloc failed");
    return;
  }
  gOut->SetPinout(kBclkPin, kLrcPin, kDinPin);
  gOut->SetGain(0.7);
  gOut->SetOutputModeMono(true);
}

static bool beginClip(const uint8_t *data, unsigned len, Clip clip) {
  if (gOut == nullptr || gFile == nullptr || gMp3 == nullptr) {
    return false;
  }
  const uint32_t now = millis();
  if (clip == Clip::Alarm && static_cast<int32_t>(now - gNextStartMs) < 0) {
    return false;
  }
  if (gMp3->isRunning()) {
    gMp3->stop();
  }
  if (!gFile->open(data, static_cast<uint32_t>(len))) {
    gSoundOn = false;
    gClip = Clip::None;
    return false;
  }
  gSoundOn = gMp3->begin(gFile, gOut);
  if (!gSoundOn) {
    gNextStartMs = now + 1000;
    gClip = Clip::None;
    Serial.println("sound begin failed");
    return false;
  }
  gClip = clip;
  feedAudio();
  return true;
}

static void stopSound() {
  if (gMp3 != nullptr && gMp3->isRunning()) {
    gMp3->stop();
  }
  gSoundOn = false;
  gClip = Clip::None;
}

static void serviceSound(bool wantAlarm) {
  if (gClip == Clip::Octopus) {
    if (gMp3 != nullptr && gMp3->isRunning() && gMp3->loop()) {
      return;
    }
    stopSound();
  }

  if (!wantAlarm) {
    if (gClip == Clip::Alarm) {
      stopSound();
    }
    return;
  }

  if (gClip != Clip::Alarm || !gSoundOn || gMp3 == nullptr || !gMp3->isRunning()) {
    beginClip(kErrorMp3, kErrorMp3Len, Clip::Alarm);
    return;
  }
  if (!gMp3->loop()) {
    stopSound();
    beginClip(kErrorMp3, kErrorMp3Len, Clip::Alarm);
  }
}

static void initRfid() {
  SPI.begin(kRfidSckPin, kRfidMisoPin, kRfidMosiPin, kRfidSsPin);
  gRfid.PCD_Init();
  const byte version = gRfid.PCD_ReadRegister(MFRC522::VersionReg);
  gRfidOk = version != 0x00 && version != 0xFF;
  Serial.printf("rfid %s 0x%02x\n", gRfidOk ? "ok" : "fail", version);
}

static void armKey() {
  gArmedKey = true;
  if (gAlarm) {
    gAlarm = false;
    writeLeds(false);
  }
  beginClip(kOctopusMp3, kOctopusMp3Len, Clip::Octopus);
  Serial.println("key armed quiet-open");
}

static void pollCard(uint32_t now) {
  if (!gRfidOk) {
    return;
  }
  const bool seen = gRfid.PICC_IsNewCardPresent() && gRfid.PICC_ReadCardSerial();
  if (seen) {
    gRfid.PICC_HaltA();
    gRfid.PCD_StopCrypto1();
    gLastCardMs = now;
    if (gCardHeld) {
      return;
    }
    gCardHeld = true;
    armKey();
    return;
  }
  if (gCardHeld && now - gLastCardMs >= kCardGoneMs) {
    gCardHeld = false;
  }
}

static bool senseMagnet(int mv) {
  const int delta = mv - gIdleMv;
  return delta <= -kDeltaMv || delta >= kDeltaMv;
}

static void onGateClosed() {
  if (gAlarm) {
    Serial.println("gate closed alarm clear");
  }
  gAlarm = false;
  gArmedKey = false;
  writeLeds(false);
}

static void onGateOpened() {
  if (gArmedKey) {
    gArmedKey = false;
    gAlarm = false;
    writeLeds(false);
    Serial.println("gate open quiet key");
    return;
  }
  gAlarm = true;
  writeLeds(true);
  Serial.println("gate open ALARM");
}

static void updateGate(bool nearNow) {
  if (nearNow) {
    gLeaveMiss = 0;
    if (!gWasNear) {
      gWasNear = true;
      onGateClosed();
    }
    gMagnetNear = true;
    return;
  }

  if (!gWasNear) {
    gMagnetNear = false;
    return;
  }

  ++gLeaveMiss;
  if (gLeaveMiss < kLeaveHoldScans) {
    return;
  }

  gWasNear = false;
  gMagnetNear = false;
  gLeaveMiss = 0;
  onGateOpened();
}

void setup() {
  digitalWrite(kLed1Pin, LOW);
  digitalWrite(kLed2Pin, LOW);
  digitalWrite(kLed3Pin, LOW);
  pinMode(kLed1Pin, OUTPUT);
  pinMode(kLed2Pin, OUTPUT);
  pinMode(kLed3Pin, OUTPUT);
  writeLeds(false);

  analogReadResolution(12);
  analogSetPinAttenuation(kHallPin, ADC_11db);

  Serial.begin(115200);
  initRfid();
  Serial.println("5a gate alarm. Calibrating. Keep magnet away.");
  calibrateIdle();
  initSound();
  Serial.printf("idle hall:%d mV\n", gIdleMv);
}

void loop() {
  static uint32_t lastScanMs = 0;
  static uint32_t lastCardMs = 0;
  const uint32_t now = millis();

  if (now - lastCardMs >= kCardPollMs) {
    lastCardMs = now;
    pollCard(now);
    feedAudio();
  }

  if (now - lastScanMs >= kScanMs) {
    lastScanMs = now;
    const int mv = readHallMv();
    const bool near = senseMagnet(mv);
    updateGate(near);
    feedAudio();
    serviceSound(gAlarm);

    const int delta = mv - gIdleMv;
    Serial.printf("hall:%d", mv);
    if (delta <= -kDeltaMv) {
      Serial.print("N");
    } else if (delta >= kDeltaMv) {
      Serial.print("S");
    }
    Serial.printf("  gate:%s led:%s%s%s%s\n",
                  gMagnetNear ? "closed" : "open",
                  gAlarm ? "on" : "off",
                  gSoundOn ? " snd" : "",
                  gArmedKey ? " key" : "",
                  gAlarm ? " ALARM" : "");
  }

  feedAudio();
  serviceSound(gAlarm);
}
