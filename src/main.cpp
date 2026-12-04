#include <Arduino.h>
#include <SPI.h>
#include <AudioFileSourcePROGMEM.h>
#include <AudioGeneratorMP3.h>
#include <AudioOutputI2S.h>
#include <MFRC522.h>

#include "crossing_mp3.h"

// Experiment 5a: gate open alarm.
// Pin map matches the gp1–gp6 shared board layout for the same parts.
// The expansion-board jumper is set to 5V, so every red pin is 5V.
//
// Gate magnet: one 49E Hall sensor. Gate closed = magnet near.
// Gate open (magnet leaves) without an Octopus key tap = alarm.
// Alarm = three LEDs blink together + looping alarm.mp3 clip.
// Key tap plays the usual octopus.mp3 beep and arms a quiet open.
// Authorized open: three LEDs flash once (brief on), no alarm sound.
// Closing the gate again clears alarm/flash and clears the key arm.
//
// 49E, 3.3V only. Same ADC1 input the groups use as Hall Z:
//   VCC -> the 3.3V pin at the board edge.
//   GND -> GND under that 3.3V pin.
//   OUT -> yellow 35 (GPIO35, input-only).
// Boot with the magnet away so idle calibration is clean. Then close the
// gate so the magnet sits near the sensor. Marked face toward the magnet.
//
// Three 5V LEDs with built-in resistors (gp5 style, plus one more).
// Red wire to the GPIO yellow pin, black wire to black G.
// Never wire an LED to a red 5V pin.
//   LED1 -> yellow 18, LED2 -> yellow 19, LED3 -> yellow R23.
// R23 is the board print for GPIO23. No servo on this experiment.
//
// MAX98357A, 5V supply (same as gp2/gp3/gp4/gp6):
//   LRC -> yellow 17, BCLK -> yellow 16, DIN -> yellow 4.
//   VIN -> P4 red 5V (not 3.3V). GND -> P4 black.
//   Leave GAIN and SD empty.
//
// RC522, 3.3V only. Same plug map as gp6. Do not use a red 5V pin.
//   3.3V -> the middle 3.3V pin. GND -> black under that pin.
//   Edge 3.3V feeds the gate 49E; middle 3.3V feeds only the RC522.
//   RST -> yellow 32, SDA -> yellow 26, SCK -> yellow 33,
//   MOSI -> yellow 25, MISO -> yellow 34.
//   IRQ stays empty. P35 yellow is the Hall input, not a reader pin.
//   P34 and P35 are input-only, so RST cannot sit on either.

static constexpr int kLed1Pin = 18;
static constexpr int kLed2Pin = 19;
static constexpr int kLed3Pin = 23;
static constexpr int kHallPin = 35;

static constexpr int kAdcMax = 4095;
static constexpr int kAdcFullScaleMv = 3300;
static constexpr int kDeltaMv = 250;
static constexpr uint32_t kScanMs = 200;
static constexpr int kSamples = 8;
static constexpr int kCalRounds = 16;
static constexpr int kLeaveHoldScans = 2;
static constexpr uint32_t kBlinkHalfMs = 250;
static constexpr uint32_t kKeyFlashMs = 400;

static constexpr int kLrcPin = 17;
static constexpr int kBclkPin = 16;
static constexpr int kDinPin = 4;

static constexpr int kRfidSsPin = 26;
static constexpr int kRfidRstPin = 32;
static constexpr int kRfidSckPin = 33;
static constexpr int kRfidMosiPin = 25;
static constexpr int kRfidMisoPin = 34;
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
static uint32_t gKeyFlashUntil = 0;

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

static bool beginClip(const uint8_t *data, unsigned len, Clip clip);
static void stopSound();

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

static void clearLeds() {
  gAlarm = false;
  gKeyFlashUntil = 0;
  writeLeds(false);
}

static void startKeyFlash(uint32_t now) {
  gAlarm = false;
  gKeyFlashUntil = now + kKeyFlashMs;
  writeLeds(true);
}

static void serviceLeds(uint32_t now) {
  if (gKeyFlashUntil != 0) {
    if (static_cast<int32_t>(now - gKeyFlashUntil) >= 0) {
      gKeyFlashUntil = 0;
      writeLeds(false);
    } else {
      writeLeds(true);
    }
    return;
  }

  if (!gAlarm) {
    writeLeds(false);
    return;
  }

  // Unauthorized open: blink all three LEDs together (~2 Hz).
  static bool blinkOn = false;
  static uint32_t lastToggleMs = 0;
  if (now - lastToggleMs >= kBlinkHalfMs) {
    lastToggleMs = now;
    blinkOn = !blinkOn;
    writeLeds(blinkOn);
  }
}

static void playRawBeep() {
  // Square-wave beep; same I2S pins, no MP3. Pins stay LRC17 BCLK16 DIN4.
  if (gOut == nullptr) {
    return;
  }
  Serial.println("boot beep raw");
  gOut->SetOutputModeMono(false);
  gOut->SetGain(1.0f);
  gOut->SetBitsPerSample(16);
  gOut->SetChannels(2);
  gOut->SetRate(16000);
  if (!gOut->begin()) {
    Serial.println("raw beep begin failed");
    return;
  }
  for (int i = 0; i < 8000; ++i) {
    const int16_t sample = ((i / 8) & 1) ? 22000 : -22000;
    int16_t frame[2] = {sample, sample};
    while (!gOut->ConsumeSample(frame)) {
      delay(1);
    }
  }
  gOut->SetGain(1.0f);
  gOut->SetOutputModeMono(true);
  Serial.println("boot beep raw done");
}

static void playBootBeep() {
  // Same pins as alarm/key. If silent, check amp wiring / VIN 5V / GAIN&SD empty.
  playRawBeep();
  Serial.println("boot beep octopus");
  if (!beginClip(kOctopusMp3, kOctopusMp3Len, Clip::Octopus)) {
    Serial.println("boot beep failed");
    return;
  }
  const uint32_t deadline = millis() + 2500;
  while (gMp3 != nullptr && gMp3->isRunning() &&
         static_cast<int32_t>(millis() - deadline) < 0) {
    if (!gMp3->loop()) {
      break;
    }
    delay(1);
  }
  stopSound();
}

static void initSound() {
  gOut = new HeldOutput();
  gFile = new AudioFileSourcePROGMEM(kAlarmMp3, kAlarmMp3Len);
  const int bytes = AudioGeneratorMP3::preAllocSize();
  void *space = malloc(bytes);
  gMp3 = new AudioGeneratorMP3(space, bytes);
  if (!gOut || !gFile || !gMp3 || space == nullptr) {
    Serial.println("sound alloc failed");
    return;
  }
  gOut->SetPinout(kBclkPin, kLrcPin, kDinPin);
  gOut->SetGain(1.0);
  gOut->SetOutputModeMono(true);
  Serial.printf("sound ready bclk%d lrc%d din%d gain1.0\n", kBclkPin, kLrcPin,
                kDinPin);
  Serial.println("amp: VIN->P4 red 5V, GND->P4 black, GAIN/SD empty");
  playBootBeep();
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
    if (!beginClip(kAlarmMp3, kAlarmMp3Len, Clip::Alarm)) {
      Serial.println("alarm start failed");
    }
    return;
  }
  if (!gMp3->loop()) {
    stopSound();
    beginClip(kAlarmMp3, kAlarmMp3Len, Clip::Alarm);
  }
}

static void initRfid() {
  // Same bring-up as gp6: hold RST high before and after PCD_Init.
  pinMode(kRfidRstPin, OUTPUT);
  digitalWrite(kRfidRstPin, HIGH);
  SPI.begin(kRfidSckPin, kRfidMisoPin, kRfidMosiPin, kRfidSsPin);
  gRfid.PCD_Init();
  digitalWrite(kRfidRstPin, HIGH);
  const byte version = gRfid.PCD_ReadRegister(MFRC522::VersionReg);
  gRfidOk = version != 0x00 && version != 0xFF;
  Serial.printf("rfid %s 0x%02x\n", gRfidOk ? "ok" : "fail", version);
}

static void armKey() {
  gArmedKey = true;
  if (gAlarm || gKeyFlashUntil != 0) {
    clearLeds();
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
  gArmedKey = false;
  clearLeds();
}

static void onGateOpened() {
  const uint32_t now = millis();
  if (gArmedKey) {
    gArmedKey = false;
    startKeyFlash(now);
    Serial.println("gate open key flash");
    return;
  }
  gKeyFlashUntil = 0;
  gAlarm = true;
  Serial.println("gate open ALARM blink");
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
  Serial.println("pins led18+19+23 hall35 snd17/16/4 rfid26/32/33/25/34");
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
    const char *ledName = "off";
    if (gAlarm) {
      ledName = "blink";
    } else if (gKeyFlashUntil != 0) {
      ledName = "flash";
    }
    Serial.printf("  gate:%s led:%s%s%s%s\n",
                  gMagnetNear ? "closed" : "open",
                  ledName,
                  gSoundOn ? " snd" : "",
                  gArmedKey ? " key" : "",
                  gAlarm ? " ALARM" : "");
  }

  serviceLeds(now);
  feedAudio();
  serviceSound(gAlarm);
}
