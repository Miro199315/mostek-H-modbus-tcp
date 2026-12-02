// WT32-ETH01, L298N, AS5600. Arduino-ESP32 3.x + ArduinoJson 7.x.
#include <Arduino.h>
#include <WT32UartCapture.h>
#include <Network.h>
#include <ETH.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ArduinoOTA.h>
#include <Update.h>
#include <ArduinoJson.h>
#include <esp_task_wdt.h>
#include <esp_system.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include "motion.h"
#include "error_log.h"
#include "uart_capture.h"
#include <esp_attr.h>
#include <driver/gpio.h>
#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif
#ifndef DRYER_BOOTSTRAP_WIFI
#define DRYER_BOOTSTRAP_WIFI ""
#endif
#ifndef DRYER_BOOTSTRAP_WIFI_PASSWORD
#define DRYER_BOOTSTRAP_WIFI_PASSWORD ""
#endif
#ifndef DRYER_BOOTSTRAP_OTA_PASSWORD
#define DRYER_BOOTSTRAP_OTA_PASSWORD ""
#endif
#ifndef DRYER_WIFI_NETWORKS
#define DRYER_WIFI_NETWORKS "[]"
#endif

constexpr uint16_t FIRMWARE_VERSION = 460;
constexpr unsigned CLIENT_COUNT = 3;
constexpr int NO_OWNER = -1, WEB_OWNER = 100, USB_OWNER = 101;
constexpr uint32_t FLAP_LEASE_MS = 10000;
constexpr uint32_t LIFT_LEASE_MS = 1500;
const IPAddress ethernetIP(192,168,1,13), gatewayIP(192,168,1,1), subnet(255,255,255,0);
SemaphoreHandle_t motionMutex;
bool driverReady = false, maintenance = false;
bool ethOnline = false, wifiOnline = false;
uint16_t liftCommand = 0, liftPwm = 0, liftActual = 0, previousLift = 0;
uint32_t liftAt = 0, liftOffAt = 0, flapAt = 0;
int liftOwner = NO_OWNER, flapOwner = NO_OWNER;
bool liftArmed = false, liftUsesEthernet = false, flapUsesEthernet = false;
uint16_t stagedTarget = 0, heartbeatSequence = 0;
NetworkServer modbusServer(502);
struct ModbusSession {
  NetworkClient client;
  uint8_t buffer[260] = {};
  size_t used = 0;
  uint32_t frameAt = 0, lastActivity = 0;
  bool ethernet = false;
  char peer[20] = "";
  uint32_t rxBytes = 0, frames = 0;
};
ModbusSession sessions[CLIENT_COUNT];
WebServer web(80);
String controlToken;
bool serverStarted = false, otaStarted = false, rebootPending = false;
bool uploadAccepted = false, uploadFailed = false, uploadSucceeded = false;
uint32_t rebootAt = 0, otaLastByte = 0;
bool watchdogReady = false, mainWatchdog = false, controlWatchdog = false;
uint32_t bootId = 0, ethernetDrops = 0, wifiDrops = 0, serverRestarts = 0;
uint32_t lastControlAt = 0;
bool previousEthernet = false, previousWireless = false;

const char* resetReasonText() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "Wlaczenie zasilania";
    case ESP_RST_BROWNOUT: return "Spadek napiecia zasilania (brownout)";
    case ESP_RST_TASK_WDT: return "Watchdog zadania: brak postepu programu";
    case ESP_RST_INT_WDT: return "Watchdog przerwan";
    case ESP_RST_WDT: return "Watchdog sprzetowy";
    case ESP_RST_PANIC: return "Blad programu (panic)";
    case ESP_RST_SW: return "Restart programowy / OTA";
    case ESP_RST_EXT: return "Reset zewnetrzny";
    default: return "Inna przyczyna resetu";
  }
}

void feedMainWatchdog() {
  if (mainWatchdog) esp_task_wdt_reset();
}

void setupWatchdog() {
  esp_task_wdt_config_t config{};
  config.timeout_ms = 15000;
  config.idle_core_mask = 0;
  config.trigger_panic = true;
  esp_err_t result = esp_task_wdt_init(&config);
  if (result == ESP_ERR_INVALID_STATE) result = esp_task_wdt_reconfigure(&config);
  watchdogReady = result == ESP_OK;
  if (watchdogReady) {
    mainWatchdog = esp_task_wdt_status(nullptr) == ESP_OK ||
                   esp_task_wdt_add(nullptr) == ESP_OK;
  }
  Serial.printf("Watchdog 15 s: %s\n", mainWatchdog ? "aktywny" : "BLAD");
}

void lockMotion() { xSemaphoreTake(motionMutex, portMAX_DELAY); }
void unlockMotion() { xSemaphoreGive(motionMutex); }

ErrorJournal errorJournal;
bool journalInitialized = false;
uint16_t loggedEncoderReason = 0;
uint32_t lastJournalWriteAt = 0;
int diagnosticSession = -1;
char webPeer[20] = "";
RTC_NOINIT_ATTR uint32_t rtcLogMagic;
RTC_NOINIT_ATTR uint32_t rtcNetworkStage;
RTC_NOINIT_ATTR uint32_t rtcControlStage;
constexpr uint32_t TRACE_MAGIC = 0x464C5431;

const char* networkStageName(uint32_t stage) {
  switch (stage) {
    case 1: return "petla glowna";
    case 2: return "oczekiwanie na mutex silnikow";
    case 3: return "odtwarzanie serwerow";
    case 4: return "obsluga Modbus TCP";
    case 5: return "obsluga HTTP";
    case 6: return "diagnostyka UART TX";
    case 7: return "Arduino OTA";
    case 8: return "zapis dziennika NVS";
    case 9: return "koniec obiegu / odpoczynek";
    default: return "inicjalizacja / brak sladu";
  }
}

const char* controlStageName(uint32_t stage) {
  switch (stage) {
    case 1: return "oczekiwanie na mutex";
    case 2: return "odczyt enkodera I2C";
    case 3: return "sterowanie napedami";
    case 4: return "koniec obiegu";
    default: return "inicjalizacja / brak sladu";
  }
}

// Caller already holds motionMutex (or setup has not started the control task).
void journalEvent(uint8_t severity, uint16_t code, const char* message, const char* hint, int sessionIndex) {
  if (!journalInitialized) return;
  ErrorEvent event{};
  event.bootId = bootId;
  event.bootNumber = errorJournal.bootNumber;
  event.uptimeMs = uint64_t(esp_timer_get_time() / 1000);
  event.code = code;
  event.severity = severity;
  event.owner = flapOwner;
  event.scale = scaleReading();
  event.target = scaleTarget;
  event.raw = rawAngle;
  event.encoderAgeMs = previousEncoderTime ? millis() - previousEncoderTime : UINT32_MAX;
  event.pwm = flapOutputPwm;
  event.flags = (ethOnline ? 1 : 0) | (wifiOnline ? 2 : 0) | (sensorOK ? 4 : 0) |
                (calibrated ? 8 : 0) | (moving ? 16 : 0) | (manualJog ? 32 : 0) |
                (calibratingMotor ? 64 : 0) | (maintenance ? 128 : 0) |
                (flapOutputPwm ? 256 : 0);
  event.heartbeatAgeMs = flapOwner == NO_OWNER ? UINT32_MAX : millis() - flapAt;
  event.rxAgeMs = UINT32_MAX;
  event.i2cRegister = i2cLastRegister;
  event.i2cTx = i2cTxResult;
  event.i2cExpected = i2cExpectedBytes;
  event.i2cReceived = i2cReceivedBytes;
  event.encoderStatus = encoderStatusByte;
  event.encoderError = encoderFault;
  event.networkStage = uint8_t(rtcNetworkStage);
  event.controlStage = uint8_t(rtcControlStage);
  event.freeHeap = ESP.getFreeHeap();
  if (sessionIndex >= 0 && sessionIndex < int(CLIENT_COUNT)) {
    const auto& session = sessions[sessionIndex];
    snprintf(event.peer, sizeof(event.peer), "%s", session.peer);
    event.rxAgeMs = millis() - session.lastActivity;
    event.rxBytes = session.rxBytes;
    event.frames = session.frames;
    event.buffered = session.used;
    if (session.used >= 8) { event.unit = session.buffer[6]; event.function = session.buffer[7]; }
    if (session.used >= 10) event.address = uint16_t(session.buffer[8]) << 8 | session.buffer[9];
    if (session.used >= 12) event.count = uint16_t(session.buffer[10]) << 8 | session.buffer[11];
  } else if (flapOwner == WEB_OWNER) {
    snprintf(event.peer, sizeof(event.peer), "%s", webPeer);
  } else if (flapOwner == USB_OWNER) {
    snprintf(event.peer, sizeof(event.peer), "USB");
  }
  snprintf(event.message, sizeof(event.message), "%s", message);
  snprintf(event.hint, sizeof(event.hint), "%s", hint);
  errorJournal.append(event);
}

void captureMotionFaultDiagnostic(uint16_t code, const char* message, const char* hint) {
  const int session = diagnosticSession >= 0 ? diagnosticSession : flapOwner;
  journalEvent(2, code, message, hint, session);
}

void captureEncoderDiagnostic(bool valid) {
  if (!journalInitialized) return;
  const uint16_t reason = valid ? 0 : encoderFault;
  if (reason == loggedEncoderReason) return;
  loggedEncoderReason = reason;
  journalEvent(valid ? 0 : 1, valid ? 201 : reason,
    valid ? "Enkoder ponownie odpowiada prawidlowo." : encoderFaultText(),
    valid ? "Odzyskano odczyt. Po krotkiej przerwie aktywne polecenie moze byc kontynuowane; po trwalym STOP wymagane nowe polecenie." :
      "Szczegoly: rejestr I2C, kod endTransmission i oczekiwana/odebrana liczba bajtow. Przyczyna elektryczna wymaga pomiaru.",
    -1);
}

void captureMotionCompletion() {
  journalEvent(0, 220, "Dojazd zakonczony: pozycja potwierdzona trzema swiezymi odczytami.",
    "PWM wylaczone, pozycja w tolerancji, bit AT_TARGET aktywny. Mozna zakonczyc sesje bez alarmu.", flapOwner);
}

uint32_t busResetCount = 0, lastBusResetAt = 0;

bool recoverEncoderBus() {
  Wire.end();
  pinMode(17, INPUT_PULLUP);
  digitalWrite(5, HIGH);
  pinMode(5, OUTPUT_OPEN_DRAIN);
  bool clockHigh = digitalRead(5) == HIGH;
  for (unsigned pulse = 0; pulse < 9 && clockHigh && digitalRead(17) == LOW; ++pulse) {
    digitalWrite(5, LOW); delayMicroseconds(5);
    digitalWrite(5, HIGH);
    unsigned wait = 0;
    while (digitalRead(5) == LOW && ++wait < 20) delayMicroseconds(5);
    if (digitalRead(5) == LOW) { clockHigh = false; break; }
    delayMicroseconds(5);
  }
  if (clockHigh && digitalRead(5) == HIGH) {
    digitalWrite(17, LOW); pinMode(17, OUTPUT_OPEN_DRAIN);
    delayMicroseconds(5);
    digitalWrite(17, HIGH); delayMicroseconds(5);
  }
  pinMode(17, INPUT_PULLUP);
  pinMode(5, INPUT_PULLUP);
  const bool initialized = Wire.begin(17, 5);
  Wire.setClock(100000);
  Wire.setTimeOut(20);
  return initialized && clockHigh;
}

void serviceErrorJournal() {
  if (!journalInitialized || millis() - lastJournalWriteAt < 500) return;
  ErrorEvent pending{};
  lockMotion();
  const bool ready = !moving && !liftCommand && (!maintenance || rebootPending) &&
      errorJournal.nextPending(pending, uint64_t(esp_timer_get_time() / 1000));
  unlockMotion();
  if (!ready) return;
  lastJournalWriteAt = millis();
  feedMainWatchdog();
  const bool written = errorJournal.write(pending); // No motor mutex during flash commit.
  lockMotion();
  errorJournal.acknowledge(pending, written);
  unlockMotion();
  feedMainWatchdog();
}

void encodeErrorEvent(JsonObject object, const ErrorEvent& event) {
  object["sequence"] = event.sequence;
  object["bootId"] = event.bootId;
  object["bootNumber"] = event.bootNumber;
  object["uptimeMs"] = event.uptimeMs;
  object["lastUptimeMs"] = event.lastUptimeMs;
  object["repeats"] = event.repeats;
  object["severity"] = event.severity;
  object["code"] = event.code;
  object["message"] = String(event.message);
  object["hint"] = String(event.hint);
  object["peer"] = String(event.peer);
  object["owner"] = event.owner;
  object["scaleValid"] = bool(event.flags & 8) && bool(event.flags & 4);
  object["scale"] = event.scale;
  object["target"] = event.target;
  object["raw"] = event.raw;
  object["pwm"] = event.pwm;
  object["moving"] = bool(event.flags & 16);
  object["ethOnline"] = bool(event.flags & 1);
  object["sensorOK"] = bool(event.flags & 4);
  object["flags"] = event.flags;
  object["heartbeatAgeMs"] = event.heartbeatAgeMs;
  object["rxAgeMs"] = event.rxAgeMs;
  object["encoderAgeMs"] = event.encoderAgeMs;
  object["rxBytes"] = event.rxBytes;
  object["frames"] = event.frames;
  object["bufferedBytes"] = event.buffered;
  object["unit"] = event.unit;
  object["function"] = event.function;
  object["address"] = event.address;
  object["countOrValue"] = event.count;
  object["i2cRegister"] = event.i2cRegister;
  object["i2cTx"] = event.i2cTx;
  object["i2cExpected"] = event.i2cExpected;
  object["i2cReceived"] = event.i2cReceived;
  object["encoderStatus"] = event.encoderStatus;
  object["encoderError"] = event.encoderError;
  object["networkStage"] = networkStageName(event.networkStage);
  object["controlStage"] = controlStageName(event.controlStage);
  object["freeHeap"] = event.freeHeap;
}


void haltLift(bool disarm) {
  if (liftDirection) {
    previousLift = liftDirection;
    liftOffAt = millis();
  }
  stopLift();
  liftActual = liftCommand = liftPwm = 0;
  if (disarm) {
    liftArmed = false;
    liftOwner = NO_OWNER;
  }
}

void haltAll() {
  stopFlap();
  flapOwner = NO_OWNER;
  haltLift(true);
}

bool ownerOnline(bool ethernet) { return ethernet ? ethOnline : wifiOnline; }

// All I2C and motor state is owned by this task or accessed under motionMutex.
// It continues monitoring motor leases while synchronous HTTP handles a slow client.
void controlTask(void*) {
  controlWatchdog = watchdogReady && esp_task_wdt_add(nullptr) == ESP_OK;
  uint32_t lastEncoderPollAt = millis() - ENCODER_INTERVAL_MS;
  for (;;) {
    EncoderReading sample{};
    bool acquired = false;
    uint32_t now = millis();
    if (now - lastEncoderPollAt >= ENCODER_INTERVAL_MS) {
      lastEncoderPollAt = now;
      rtcControlStage = 2;
      sample = acquireEncoderReading();
      acquired = true;
    }
    rtcControlStage = 1;
    lockMotion();
    now = millis();
    if (acquired) applyEncoderReading(sample, now);
    rtcControlStage = 3;
    if (maintenance || !driverReady) {
      haltAll();
    } else {
      if (moving && flapOwner != USB_OWNER &&
          (flapOwner == NO_OWNER || !ownerOnline(flapUsesEthernet) || now - flapAt > FLAP_LEASE_MS)) {
        if (!ownerOnline(flapUsesEthernet)) {
          recordMotionFault(2, 9, "Utracono polaczenie sieciowe sterujace klapka.", "Sprawdz kabel Ethernet lub polaczenie Wi-Fi. Po odzyskaniu polaczenia wyslij nowe polecenie.");
        } else {
          recordMotionFault(2, 10, "Brak odswiezania polecenia klapki przez 10 sekund.", "Pozostaw strone sterowania otwarta. Klient Modbus powinien zapisywac rejestr 13 co 500 ms w tej samej sesji.");
        }
        stopFlap();
        flapOwner = NO_OWNER;
      }
      updateFlap(now);
      if (!moving) flapOwner = NO_OWNER;
      if (liftOwner != NO_OWNER &&
          (!ownerOnline(liftUsesEthernet) || now - liftAt > LIFT_LEASE_MS)) haltLift(true);
      if (liftArmed && liftCommand && liftPwm) {
        if (previousLift && liftCommand != previousLift && now - liftOffAt < 700) {
          stopLift();
          liftActual = 0;
        } else {
          // The existing dryer receiver already ramps the requested PWM over 2 s.
          const bool up = liftCommand == 1;
          analogWrite(up ? LIFT_B : LIFT_A, 0);
          analogWrite(up ? LIFT_A : LIFT_B, uint32_t(liftPwm) * 255 / 1000);
          liftDirection = liftCommand;
          liftActual = liftPwm;
        }
      } else {
        if (liftDirection) {
          previousLift = liftDirection;
          liftOffAt = now;
        }
        stopLift();
        liftActual = 0;
      }
    }
    lastControlAt = millis();
    rtcControlStage = 4;
    const bool resetBus = encoderFault == 1 && encoderFailures >= ENCODER_FAILURE_LIMIT &&
      !moving && !maintenance && now - lastBusResetAt >= 5000;
    if (resetBus) { lastBusResetAt = now; ++busResetCount; }
    unlockMotion();
    if (resetBus) {
      rtcControlStage = 2;
      const bool recovered = recoverEncoderBus();
      lockMotion();
      journalEvent(recovered ? 0 : 1, 202,
        recovered ? "Wykonano probe odblokowania I2C i ponowna inicjalizacje Wire." :
                    "Proba odblokowania I2C: niski SCL lub nieudana inicjalizacja Wire.",
        "Przywrocenie odczytu zostanie osobno potwierdzone kodem 201. Trwaly blad wymaga sprawdzenia polaczen i zasilania.",
        -1);
      unlockMotion();
    }
    if (controlWatchdog) esp_task_wdt_reset();
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

const char* sessionCloseText(uint16_t cause) {
  switch (cause) {
    case 112: return "WT32 zamknal bezczynna sesje Modbus: 30 s bez danych.";
    case 113: return "Nie wyslano calej odpowiedzi Modbus TCP.";
    case 114: return "Odrzucono naglowek MBAP: zly Protocol ID lub dlugosc.";
    case 115: return "Przekroczono pojemnosc bufora ramki Modbus.";
    case 116: return "Nie odebrano calej ramki Modbus w ciagu 500 ms.";
    case 117: return "Sesja Modbus zamknieta przez WT32 na czas OTA.";
    case 118: return "Sesja Modbus zamknieta przez WT32 po zmianie stanu sieci.";
    default: return "Stos TCP zglosil rozlaczenie klienta Modbus.";
  }
}

void closeSessionWithReason(unsigned index, uint16_t cause) {
  lockMotion();
  if (sessions[index].peer[0]) {
    const bool controlled = (flapOwner == int(index) && moving) || liftOwner == int(index);
    journalEvent(controlled ? 2 : 0, cause, sessionCloseText(cause),
      "Dane klienta i ostatniej ramki sa w szczegolach. Samo TCP nie rozstrzyga, czy klient sie zresetowal, zamknal aplikacje czy przerwano kabel.",
      index);
    if (liftOwner == int(index)) haltLift(true);
    if (flapOwner == int(index) && moving && !flapAtTarget()) {
      diagnosticSession = int(index);
      recordMotionFault(2, 11, sessionCloseText(cause), "Sesja sterujaca zamknieta. Ruch zatrzymany; wymagane nowe polecenie.");
      diagnosticSession = -1;
      stopFlap();
      flapOwner = NO_OWNER;
    }
  }
  if (flapOwner == int(index)) flapOwner = NO_OWNER;
  sessions[index].used = 0;
  sessions[index].peer[0] = 0;
  unlockMotion();
  sessions[index].client.stop();
}

void closeSession(unsigned index) { closeSessionWithReason(index, 111); }

uint16_t get16(const uint8_t* data) { return uint16_t(data[0]) << 8 | data[1]; }
void put16(uint8_t* data, uint16_t value) { data[0] = value >> 8; data[1] = value; }

uint16_t registerValue(uint16_t reg) {
  switch (reg) {
    case 0: return liftCommand;
    case 1: return liftPwm;
    case 2: return liftActual;
    case 3: return liftDirection;
    case 4: return liftArmed;
    case 5: return FIRMWARE_VERSION;
    case 6: return stagedTarget;
    case 7: return 0;
    case 8: return encoderFresh() && calibrated ? uint16_t(constrain(lroundf(scaleReading() * 10), 0L, 100L)) : 0xFFFF;
    case 9: return (driverReady ? 1 : 0) | (encoderFresh() ? 2 : 0) | (calibrated ? 4 : 0) |
                   (moving ? 8 : 0) | (flapAtTarget() ? 16 : 0) |
                   (motionFault ? 32 : 0) | (maintenance ? 64 : 0) | (encoderRecovering && !motionFault ? 128 : 0);
    case 10: return lroundf(maxSpeed * 10);
    case 11: return lroundf(acceleration * 10);
    case 12: return motionFault;
    case 13: return heartbeatSequence;
    case 14: return 0;
    case 15: return rawAngle;
    case 16: return motionFaultReason;
    case 17: return uint16_t(errorJournal.newest & 0xFFFF);
    case 18: return (errorJournal.storageReady && errorJournal.writeOK ? 1 : 0) |
                    (errorJournal.pending() ? 2 : 0) | (errorJournal.corruptRecords ? 4 : 0);
    case 19: {
      ErrorEvent event{};
      return errorJournal.copy(errorJournal.newest, event) ? event.code : 0;
    }
  }
  return 0;
}

bool saveTuning() {
  const float tuning[2] = {maxSpeed, acceleration};
  const bool saved = settings.putBytes("tuning", tuning, sizeof(tuning)) == sizeof(tuning);
  if (!saved) recordMotionFault(3, 12, "Nie zapisano parametrow napedu w NVS.", "Poprzednie zapisane parametry pozostaja bez zmian.");
  return saved;
}

bool startFlap(float destination, int owner, bool ethernet) {
  if (!driverReady || maintenance || moving || !calibrated || !encoderFresh()) return false;
  char command[32];
  snprintf(command, sizeof(command), "GOTO %.2f", destination);
  motionCommand(command);
  if (!moving) return false;
  flapOwner = owner;
  flapUsesEthernet = ethernet;
  flapAt = millis();
  return true;
}

// Validate the entire write before applying it. FC16 offset 0/count 2 matches ChuteLift.
uint8_t applyRegisters(unsigned index, uint16_t address, uint16_t count, const uint16_t* values) {
  uint16_t direction = liftCommand, pwm = liftPwm, destination = stagedTarget;
  uint16_t speed = lroundf(maxSpeed * 10), accel = lroundf(acceleration * 10);
  uint16_t command = 0, globalStop = 0, heartbeat = heartbeatSequence;
  bool directionWritten = false, pwmWritten = false, heartbeatWritten = false;
  for (uint16_t i = 0; i < count; ++i) {
    const uint16_t value = values[i];
    switch (address + i) {
      case 0: if (value > 2) return 3; direction = value; directionWritten = true; break;
      case 1: if (value > 1000) return 3; pwm = value; pwmWritten = true; break;
      case 6: if (value > 100) return 3; destination = value; break;
      case 7: if (value > 4) return 3; command = value; break;
      case 10: if (value < 10 || value > 120) return 3; speed = value; break;
      case 11: if (value < 10 || value > 1200) return 3; accel = value; break;
      case 13: heartbeat = value; heartbeatWritten = true; break;
      case 14: if (value > 1) return 3; globalStop = value; break;
      default: return 2;
    }
  }
  if (globalStop) { haltAll(); return 0; }
  if (maintenance || !driverReady) return 6;
  if (directionWritten && direction && (!liftArmed || liftOwner != int(index))) return 3;
  if (pwmWritten && !directionWritten && liftCommand && liftOwner != int(index)) return 6;
  if ((speed != lroundf(maxSpeed * 10) || accel != lroundf(acceleration * 10)) && moving) return 6;
  if (command == 1 && (moving || !encoderFresh() || !calibrated)) return 6;
  if ((command == 2 || command == 4) && (moving || !encoderFresh() || liftCommand || (directionWritten && direction))) return 6;
  if (command == 4 && (!scaleCaptureActive || fabsf(position) < 1 || fabsf(position) > 350)) return 3;
  if (command == 3 && moving) return 6;
  const float oldSpeed = maxSpeed, oldAccel = acceleration;
  maxSpeed = speed / 10.0f;
  acceleration = accel / 10.0f;
  if (command == 1 && !startFlap(destination / 10.0f, index, sessions[index].ethernet)) {
    maxSpeed = oldSpeed;
    acceleration = oldAccel;
    return 6;
  }
  if (command == 2 || command == 4) {
    const bool haveEncoder = readEncoder();
    const bool saved = haveEncoder && (command == 2 ? saveScaleZero() : saveScaleTen());
    if (!saved) { maxSpeed = oldSpeed; acceleration = oldAccel; return 4; }
  }
  if (command == 3 && !saveTuning()) { maxSpeed = oldSpeed; acceleration = oldAccel; return 4; }
  // A write of 0 to register 7 is an explicit flap STOP.
  if (address <= 7 && uint32_t(address) + count > 7 && command == 0) {
    stopFlap();
    flapOwner = NO_OWNER;
  }
  if (directionWritten) {
    if (direction == 0) {
      haltLift(true);
      liftArmed = true;
      liftOwner = index;
      liftUsesEthernet = sessions[index].ethernet;
    }
    if (direction && liftDirection && direction != liftDirection) haltLift(false);
    liftCommand = direction;
    liftAt = millis();
  }
  liftPwm = pwm;
  if (directionWritten && !direction) liftPwm = 0;
  stagedTarget = destination;
  heartbeatSequence = heartbeat;
  if (heartbeatWritten && flapOwner == int(index)) flapAt = millis();
  return 0;
}

void sendReply(unsigned index, const uint8_t* payload, size_t length) {
  uint8_t reply[260];
  memcpy(reply, sessions[index].buffer, 7);
  put16(reply + 4, length + 1);
  memcpy(reply + 7, payload, length);
  if (sessions[index].client.write(reply, length + 7) != length + 7) closeSessionWithReason(index, 113);
}

void replyError(unsigned index, uint8_t function, uint8_t error) {
  char message[176];
  snprintf(message, sizeof(message), "WT32 odrzucil zadanie Modbus: funkcja %u, wyjatek %u.", function, error);
  lockMotion();
  journalEvent(1, 120 + error, message,
    error == 6 ? "Sterownik zajety lub brakuje warunkow ruchu (enkoder/kalibracja/postoj). Sprawdz migawke i zadanie klienta." :
    error == 3 ? "Nieprawidlowa wartosc lub format zadania; sprawdz zakres skali 0-10 i mape rejestrow." :
    error == 2 ? "Klient uzyl nieobslugiwanego adresu rejestru." : "Sprawdz wyjatek Modbus i dokumentacje rejestrow.",
    index);
  unlockMotion();
  const uint8_t payload[] = {uint8_t(function | 0x80), error};
  sendReply(index, payload, sizeof(payload));
}

void handleRequest(unsigned index, size_t total) {
  const uint8_t* frame = sessions[index].buffer;
  if (frame[6] != 1) {
    lockMotion();
    journalEvent(1, 130, "Pominieto ramke Modbus z Unit ID innym niz 1.", "Ustaw Unit ID 1 w kliencie.", index);
    unlockMotion();
    return;
  }
  const uint8_t function = frame[7];
  const size_t length = total - 7;
  if (function == 3 || function == 4) {
    if (length != 5) { replyError(index, function, 3); return; }
    const uint16_t address = get16(frame + 8), count = get16(frame + 10);
    if (!count || count > 125) { replyError(index, function, 3); return; }
    if (uint32_t(address) + count > 20) { replyError(index, function, 2); return; }
    uint8_t payload[42] = {function, uint8_t(count * 2)};
    lockMotion();
    for (unsigned i = 0; i < count; ++i) put16(payload + 2 + i * 2, registerValue(address + i));
    unlockMotion();
    sendReply(index, payload, 2 + count * 2);
    return;
  }
  if (function != 6 && function != 16) { replyError(index, function, 1); return; }
  if ((function == 6 && length != 5) || (function == 16 && length < 6)) {
    replyError(index, function, 3); return;
  }
  const uint16_t address = get16(frame + 8), count = function == 6 ? 1 : get16(frame + 10);
  if (!count || count > 20 || (function == 16 &&
      (frame[12] != count * 2 || length != size_t(6 + count * 2)))) {
    replyError(index, function, 3); return;
  }
  if (uint32_t(address) + count > 20) { replyError(index, function, 2); return; }
  uint16_t values[20];
  for (unsigned i = 0; i < count; ++i) values[i] = get16(frame + (function == 6 ? 10 : 13 + i * 2));
  lockMotion();
  diagnosticSession = int(index);
  const uint8_t error = applyRegisters(index, address, count, values);
  diagnosticSession = -1;
  if (!error && address <= 7 && uint32_t(address) + count > 7 && values[7-address] == 1)
    journalEvent(0, 210, "Przyjeto polecenie pozycji klapki przez Modbus.",
                 "WT32 odebral zadanie; cel i klient sa w szczegolach.", index);
  unlockMotion();
  if (error) { replyError(index, function, error); return; }
  uint8_t payload[5] = {function};
  put16(payload + 1, address);
  put16(payload + 3, function == 6 ? values[0] : count);
  sendReply(index, payload, sizeof(payload));
}

void serviceModbus() {
  if (!serverStarted) return;
  for (unsigned i = 0; i < CLIENT_COUNT; ++i) {
    if (sessions[i].peer[0] && !sessions[i].client.connected()) closeSessionWithReason(i, 111);
    else if (sessions[i].peer[0] && millis() - sessions[i].lastActivity >= 30000)
      closeSessionWithReason(i, 112);
  }
  NetworkClient incoming = modbusServer.accept();
  if (incoming) {
    bool accepted = false;
    for (unsigned i = 0; i < CLIENT_COUNT; ++i) {
      if (!sessions[i].client || !sessions[i].client.connected()) {
        closeSession(i);
        sessions[i].client = incoming;
        lockMotion();
        snprintf(sessions[i].peer, sizeof(sessions[i].peer), "%s", incoming.remoteIP().toString().c_str());
        sessions[i].rxBytes = sessions[i].frames = 0;
        sessions[i].client.setNoDelay(true);
        sessions[i].client.setConnectionTimeout(250);
        sessions[i].lastActivity = millis();
        sessions[i].ethernet = incoming.localIP() == ethernetIP;
        unlockMotion();
        accepted = true;
        break;
      }
    }
    if (!accepted) incoming.stop();
  }
  for (unsigned i = 0; i < CLIENT_COUNT; ++i) {
    ModbusSession& session = sessions[i];
    for (unsigned budget = 0; budget < 260 && session.client.available(); ++budget) {
      if (session.used == 0) session.frameAt = millis();
      const int byte = session.client.read();
      if (byte < 0) break;
      lockMotion();
      session.lastActivity = millis();
      ++session.rxBytes;
      session.buffer[session.used++] = byte;
      unlockMotion();
      if (session.used >= 6) {
        const uint16_t length = get16(session.buffer + 4);
        if (get16(session.buffer + 2) != 0 || length < 2 || length > 254) { closeSessionWithReason(i, 114); break; }
        if (session.used == size_t(length + 6)) {
          lockMotion();
          ++session.frames;
          unlockMotion();
          handleRequest(i, session.used);
          lockMotion();
          session.used = 0;
          unlockMotion();
        }
      }
      if (session.used >= sizeof(session.buffer)) { closeSessionWithReason(i, 115); break; }
    }
    if (session.used && millis() - session.frameAt > 500) closeSessionWithReason(i, 116);
  }
}

void serviceNetworkLifecycle(bool ethernet, bool wireless) {
  const bool changed = ethernet != previousEthernet || (!ethernet && wireless != previousWireless);
  if (previousEthernet && !ethernet) {
    ++ethernetDrops;
    lockMotion();
    journalEvent(2, 100, ETH.linkUp() ? "Ethernet utracil adres IP przy aktywnym linku PHY." : "Ethernet: PHY zglosil brak linku.",
      "To obserwacja interfejsu. Sprawdz kabel, port switcha, zasilanie i zegar PHY; przyczyny nie mozna ustalic z samego linku.", -1);
    unlockMotion();
  } else if (!previousEthernet && ethernet) {
    lockMotion();
    journalEvent(0, 101, "Ethernet odzyskal link i adres IP.", "Serwery zostana uruchomione ponownie; napedy nie wznawiaja ruchu.", -1);
    unlockMotion();
  }
  if (previousWireless && !wireless) ++wifiDrops;
  const bool anyOnline = ethernet || wireless;
  if (serverStarted && (changed || !anyOnline)) {
    lockMotion();
    haltAll();
    unlockMotion();
    for (unsigned i = 0; i < CLIENT_COUNT; ++i) closeSessionWithReason(i, 118);
    web.client().stop();
    web.stop();
    modbusServer.end();
    if (otaStarted) { ArduinoOTA.end(); otaStarted = false; }
    serverStarted = false;
  }
  previousEthernet = ethernet;
  previousWireless = wireless;
  if (anyOnline && !serverStarted) {
    modbusServer.begin();
    web.begin();
    serverStarted = true;
    ++serverRestarts;
    if (strlen(DRYER_BOOTSTRAP_OTA_PASSWORD) &&
        strcmp(DRYER_BOOTSTRAP_OTA_PASSWORD, "CHANGE_ME")) {
      ArduinoOTA.begin();
      otaStarted = true;
    }
    Serial.printf("Serwery start #%lu ETH=%d WiFi=%d\n",
                  (unsigned long)serverRestarts, ethernet, wireless);
  }
}

bool passwordConfigured() {
  return strlen(DRYER_BOOTSTRAP_OTA_PASSWORD) > 0 && strcmp(DRYER_BOOTSTRAP_OTA_PASSWORD, "CHANGE_ME") != 0;
}

bool authenticated() { return passwordConfigured() && web.authenticate("admin", DRYER_BOOTSTRAP_OTA_PASSWORD); }

bool requireLogin() {
  web.sendHeader("Connection", "close");
  if (!passwordConfigured()) {
    web.send(503, "text/plain", "Ustaw haslo DRYER_BOOTSTRAP_OTA_PASSWORD w secrets.h.");
    return false;
  }
  if (!authenticated()) { web.requestAuthentication(); return false; }
  return true;
}

bool validToken() { return web.hasArg("token") && web.arg("token") == controlToken; }

void beginMaintenance() {
  lockMotion();
  maintenance = true;
  haltAll();
  unlockMotion();
  for (unsigned i = 0; i < CLIENT_COUNT; ++i) closeSessionWithReason(i, 117);
  otaLastByte = millis();
}

void endFailedMaintenance() {
  lockMotion();
  haltAll();
  maintenance = false;
  char description[176];
  snprintf(description, sizeof(description), "OTA przerwana lub nieudana. Update error=%u, przerwa od ostatniego pakietu=%lu ms.",
    unsigned(Update.getError()), (unsigned long)(millis() - otaLastByte));
  journalEvent(2, 170, description, "Stary program pozostaje, jesli nowa partycja nie zostala zatwierdzona. Sprawdz siec, plik aplikacji i komunikat Update.", -1);
  unlockMotion();
}

const char CONTROL_PAGE[] PROGMEM = R"html(<!doctype html><html lang="pl"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1"><title>Klapka suszarni</title>
<style>body{font:17px system-ui;margin:24px auto;padding:0 16px;max-width:600px;background:#f5f6f4;color:#183426}section{background:white;padding:20px;border-radius:12px;margin:16px 0}label{display:block;margin:14px 0}input,button{font:inherit;padding:10px;box-sizing:border-box;max-width:100%}input{width:150px}button{cursor:pointer;margin:4px;background:#1c6042;color:white;border:0;border-radius:6px}#stop{background:#ad302a}#state{white-space:pre-line}#message{min-height:28px}#faultBox{background:#fff0ed;border:2px solid #ad302a;color:#76241d;padding:16px;border-radius:8px;margin-top:16px}#faultBox p{margin:8px 0}#faultDetails{font-size:14px}a{color:#1c6042}</style>
<h1>Klapka suszarni <small>v4.6 Ethernet</small></h1><section><div id="state">Laczenie...</div>
<div id="faultBox" role="alert" hidden><strong id="faultText"></strong><p id="faultHint"></p><p id="faultDetails"></p></div></section>
<section><label>Pozycja zadana [0–10] <input id="angle" type="number" min="0" max="10" step="0.1" value="5"></label>
<button onclick="act('move')">Ustaw pozycje</button><button id="stop" onclick="act('stop')">STOP obu napedow</button>
<div hidden><label>Predkosc [°/s] <input id="speed" type="number" min="1" max="12" step="0.1" value="12"></label>
<label>Przyspieszenie i hamowanie [°/s²] <input id="accel" type="number" min="1" max="120" step="0.1" value="12"></label>
<button onclick="act('tune')">Zastosuj parametry</button><button onclick="act('save')">Zapisz parametry</button>
</div><p>Jazda od razu na 100% mocy. Przy celu korekty impulsami 100%.</p>
<h2>Kalibracja skali 0–10</h2>
<p>1. Przyciskami LEWO/PRAWO ustaw pierwszy koniec, pusc przycisk i zapisz 0.</p>
<button onclick="act('zero')">Zapisz aktualna pozycje jako 0</button>
<p>2. Podjedz recznie do drugiego konca, pusc przycisk i zapisz 10. Sterownik zapamieta kierunek oraz caly przejechany zakres.</p>
<button onclick="act('ten')">Zapisz aktualna pozycje jako 10</button>
<p id="scaleInfo"></p>
<details><summary>Zaawansowane: dobieranie impulsow silnika</summary>
<h2>Kalibracja napedu — pelna moc</h2>
<p>Enkoder wymagany. Zapewnij co najmniej 8° wolnego ruchu w wybranym kierunku. Test wykona 3 impulsy po 150 ms i zapisze czas ruchu na stopien oraz dobieg. Wykonaj osobno dla obu kierunkow.</p>
<button onclick="act('calleft')">Kalibruj LEWO</button>
<button onclick="act('calright')">Kalibruj PRAWO</button>
<p id="calibration"></p></details>
<h2>Reczne ustawianie klapki — 100%</h2>
<p>Przytrzymaj przycisk. Ruch reczny omija skale i dziala takze bez enkodera; maksymalnie 10 s na nacisniecie.</p>
<label hidden>Moc [%] <input id="power" type="number" min="1" max="100" value="100"></label>
<button class="jog" data-direction="-1" style="touch-action:none">Przytrzymaj: LEWO</button>
<button class="jog" data-direction="1" style="touch-action:none">Przytrzymaj: PRAWO</button>
<p id="message" role="status"></p></section>
<section><details><summary>Diagnostyka polaczenia</summary><p id="networkDiag" style="white-space:pre-line"></p></details></section><p><a href="/update">Aktualizacja programu OTA</a></p>
<section>
<details id="historyPanel"><summary>Historia bledow i zdarzen (pamiec sterownika)</summary>
<p>Ostatnie 16 wpisow. Numer uruchomienia i czas od startu; bez daty kalendarzowej. Powtarzajace sie zdarzenia sa grupowane. Migawka opisuje pierwsze wystapienie.</p>
<button onclick="loadErrorHistory(false)">Odswiez historie</button>
<button id="olderLogs" onclick="loadErrorHistory(true)" disabled>Starsze wpisy</button>
<p><a href="/api/logs?download=1">Pobierz pelny dziennik JSON</a></p>
<p><a href="/api/uart">Pobierz UART / Backtrace</a></p>
<p>UART v4.6: raport paniki do 4096 bajtow, zapis po automatycznym restarcie. Przed odlaczeniem zasilania zaczekaj na ponowne uruchomienie strony. Zachowaj plik ELF z tej kompilacji.</p>
<p id="logStorage" role="status"></p><div id="errorHistory"></div>
</details></section>
<script>
const token = '__TOKEN__';
let alive = false;
let busy = false;
let loaded = false;
let loadedBootId = null;
async function requestText(url, options = {}, timeoutMs = 5000) {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), timeoutMs);
  try {
    const response = await fetch(url, {...options, signal: controller.signal});
    const body = await response.text();
    if (response.status === 403) {
      alive = false;
      endJog();
      location.reload();
      throw Error('Sterownik wymaga odswiezenia strony.');
    }
    if (!response.ok) throw Error(body || 'Blad odpowiedzi sterownika.');
    return body;
  } catch (error) {
    if (error.name === 'AbortError') throw Error('Brak odpowiedzi w wymaganym czasie. Ponawiam polaczenie...');
    throw error;
  } finally {
    clearTimeout(timer);
  }
}

async function post(action, extra = {}) {
  const data = new URLSearchParams({
    token,
    action,
    ...extra,
    scale: document.querySelector('#angle').value,
    speed: document.querySelector('#speed').value,
    accel: document.querySelector('#accel').value
  });
  return requestText('/api/control', {method: 'POST', body: data}, action === 'heartbeat' || action === 'stop' ? 1000 : 5000);
}

async function act(action) {
  if (action === 'stop') alive = false;
  try {
    document.querySelector('#message').textContent = await post(action);
    if (['move', 'calleft', 'calright'].includes(action)) alive = true;
    if (action === 'stop') alive = false;
    await poll();
  } catch (error) {
    document.querySelector('#message').textContent = error.message;
  }
}

let heartbeatBusy = false;
async function maintainHeartbeat() {
  if (!alive || heartbeatBusy) return;
  heartbeatBusy = true;
  try { await post('heartbeat'); }
  catch (error) { document.querySelector('#message').textContent = error.message; }
  finally { heartbeatBusy = false; }
}
async function poll() {
  if (busy) return;
  busy = true;
  try {
    const state = JSON.parse(await requestText('/api/status', {cache: 'no-store'}));
    if (loadedBootId !== null && loadedBootId !== state.bootId) {
      alive = false;
      endJog();
      location.reload();
      return;
    }
    loadedBootId = state.bootId;
    alive = state.moving && state.webOwner;
    document.querySelector('#state').textContent = [
      `Tryb: ${state.manual ? "TEST BEZ ENKODERA" : "pozycjonowanie"}`,
      `Pozycja: ${state.scaleValid ? state.scale.toFixed(2) : "wymaga kalibracji lub odczytu enkodera"}`,
      `Cel: ${state.scaleTarget.toFixed(1)}`,
      `AS5600: ${state.sensor ? 'OK' : state.encoderRecovering ? 'chwilowa przerwa, PWM wylaczone, ponawiam odczyt' : state.encoderText}`,
      `Skala 0-10: ${state.calibrated ? 'zapisane' : 'wymaga kalibracji'}`,
      `Klapka: ${state.moving ? 'ruch' : 'postoj'} | PWM zadane: ${Math.round(state.pwm * 100 / 255)}%`,
      `Wyjscia: ${state.ready ? 'gotowe' : 'BLAD'} | OTA: ${state.maintenance ? 'aktualizacja' : 'postoj'}`,
      `Rynna: ${state.lift}`,
      `Ethernet: ${state.eth} | Wi-Fi: ${state.wifi}`
    ].join('\n');
    document.querySelector('#networkDiag').textContent = [
      'Czas pracy: ' + Math.floor(state.uptimeSeconds / 60) + ' min',
      'Ostatni restart: ' + state.resetReason,
      'Ethernet: ' + (state.ethOnline ? 'polaczony' : 'brak polaczenia') +
        ' | utraty: ' + state.ethernetDrops,
      'Ponowne uruchomienia serwerow: ' + state.serverRestarts,
      'Wolna pamiec: ' + state.freeHeap + ' B | minimum: ' + state.minHeap + ' B',
      'Najwiekszy wolny blok: ' + state.largestBlock + ' B',
      'Watchdog: siec ' + (state.mainWatchdog ? 'OK' : 'BLAD') +
        ', silniki ' + (state.controlWatchdog ? 'OK' : 'BLAD'),
      'Ostatni obieg sterowania: ' + state.controlAgeMs + ' ms temu'
    ].join('\n');
    document.querySelector('#scaleInfo').textContent = state.scaleMessage;
    document.querySelector('#calibration').textContent = state.calibrationText +
      ' | LEWO: ' + state.msLeft.toFixed(1) + ' ms/° | PRAWO: ' + state.msRight.toFixed(1) + ' ms/°';
    document.querySelector('#faultBox').hidden = !state.fault;
    document.querySelector('#faultText').textContent = state.faultText;
    document.querySelector('#faultHint').textContent = state.faultHint;
    document.querySelector('#faultDetails').textContent =
      `Kod ${state.faultReason} | PWM zadane przed zatrzymaniem: ` +

      `${Math.round(state.faultPwm * 100 / 255)}%.`;
    if (!loaded) {
      document.querySelector('#speed').value = state.speed;
      document.querySelector('#accel').value = state.accel;
      loaded = true;
    }
  } catch (error) {
    document.querySelector('#state').textContent = error.message;
  } finally {
    busy = false;
  }
}

let jogGeneration = 0;
let held = false, jogTimer = null, jogLimit = null, jogQueue = Promise.resolve();
function queueJog(action, extra = {}) {
  const generation = jogGeneration;
  jogQueue = jogQueue.then(() => {
    if (action === 'jog' && (!held || generation !== jogGeneration)) return '';
    return post(action, extra);
  }).then(text => {
    document.querySelector('#message').textContent = text;
  }).catch(error => {
    document.querySelector('#message').textContent = error.message;
    if (held) endJog();
  });
}
function endJog() {
  if (!held) return;
  held = false;
  clearInterval(jogTimer);
  clearTimeout(jogLimit);
  queueJog('jogstop');
}
for (const button of document.querySelectorAll('.jog')) {
  button.addEventListener('pointerdown', event => {
    if (held || event.button !== 0) return;
    event.preventDefault();
    held = true;
    ++jogGeneration;
    button.setPointerCapture(event.pointerId);
    const extra = {direction: button.dataset.direction, power: document.querySelector('#power').value};
    queueJog('jog', extra);
    jogTimer = setInterval(() => { if (held) queueJog('jog', extra); }, 150);
    jogLimit = setTimeout(endJog, 9500);
  });
  for (const name of ['pointerup', 'pointercancel', 'lostpointercapture'])
    button.addEventListener(name, endJog);
}
window.addEventListener('blur', endJog);
document.addEventListener('visibilitychange', () => { if (document.hidden) endJog(); });
document.querySelector('#stop').addEventListener('pointerdown', endJog);
let logsBusy = false, logsOlderLoaded = false, logBefore = 0, lastHistoryRefresh = 0;
function eventTime(ms) {
  const total = Math.floor(ms / 1000);
  return Math.floor(total / 3600) + ' h ' + Math.floor(total % 3600 / 60) + ' min ' +
    (total % 60) + ' s ' + String(ms % 1000).padStart(3, '0') + ' ms';
}
function i2cResult(code) {
  return ({'-1':'jeszcze nie wykonywano',0:'OK',1:'blad bufora',2:'NACK adresu',
    3:'NACK danych',4:'inny blad magistrali',5:'timeout'})[code] || 'kod ' + code;
}
async function loadErrorHistory(older) {
  if (logsBusy) return;
  logsBusy = true;
  try {
    const data = JSON.parse(await requestText('/api/logs' + (older && logBefore ? '?before=' + logBefore : '')));
    const container = document.querySelector('#errorHistory');
    if (!older) container.replaceChildren();
    logsOlderLoaded = older || false;
    for (const event of data.events) {
      const card = document.createElement('details');
      const heading = document.createElement('summary');
      heading.textContent = '#' + event.sequence + ' | start ' + event.bootNumber + ' | ' +
        eventTime(event.uptimeMs) + ' | kod ' + event.code + ' | ' +
        (event.severity === 2 ? 'BLAD: ' : event.severity === 1 ? 'UWAGA: ' : '') + event.message;
      if (event.severity === 2) heading.style.color = '#ad302a';
      const text = document.createElement('p');
      text.style.whiteSpace = 'pre-line';
      const age = value => value === 4294967295 ? 'nie dotyczy' : value + ' ms';
      text.textContent = [
        event.hint,
        'Powtorzenia: ' + event.repeats + '; ostatnie: ' + eventTime(event.lastUptimeMs),
        'Klient: ' + (event.peer || 'brak') + '; wlasciciel sesji: ' + event.owner,
        'Pozycja: ' + (event.scaleValid ? event.scale.toFixed(2) : 'brak skalibrowanego odczytu') +
          '; cel: ' + event.target.toFixed(1) + '; PWM: ' + Math.round(event.pwm * 100 / 255) + '%',
        'Ruch: ' + (event.moving ? 'tak' : 'nie') + '; Ethernet: ' +
          (event.ethOnline ? 'ostatnio polaczony' : 'ostatnio rozlaczony') +
          '; enkoder: ' + (event.sensorOK ? 'OK' : 'BLAD'),
        'Wiek heartbeat: ' + age(event.heartbeatAgeMs) + '; ostatnie dane TCP: ' + age(event.rxAgeMs),
        'Modbus: Unit ' + event.unit + ', funkcja ' + event.function + ', adres ' +
          event.address + ', liczba/wartosc ' + event.countOrValue +
          '; odebrane bajty ' + event.rxBytes + ', pelne ramki ' + event.frames +
          ', bajty niepelnej ramki ' + event.bufferedBytes,
        'I2C 0x36: rejestr 0x' + event.i2cRegister.toString(16) +
          '; wynik ' + event.i2cTx + ' (' + i2cResult(event.i2cTx) + ')' +
          '; bajty ' + event.i2cReceived + '/' + event.i2cExpected,
        'AS5600: ostatni odczyt statusu 0x' + event.encoderStatus.toString(16) +
          ', blad ' + event.encoderError + ', ostatni raw ' + event.raw + '; wiek poprawnego odczytu ' + age(event.encoderAgeMs),
        'Etap sieci: ' + event.networkStage + '; etap silnikow: ' + event.controlStage,
        'Wolna pamiec: ' + event.freeHeap + ' B'
      ].join('\n');
      card.append(heading, text);
      card.style.margin = '14px 0';
      container.append(card);
    }
    if (!data.events.length && !older) container.textContent = 'Brak wpisow.';
    logBefore = data.nextBefore;
    document.querySelector('#olderLogs').disabled = !data.hasMore;
    document.querySelector('#logStorage').textContent =
      'Zapis NVS: ' + (data.storageOK ? 'OK' : 'BLAD — wpisy moga byc tylko w RAM') +
      '; oczekujace: ' + data.pending + '; bledy zapisu: ' + data.writeFailures +
      '; pominiete uszkodzone wpisy: ' + data.corruptRecords;
    lastHistoryRefresh = Date.now();
  } catch (error) {
    document.querySelector('#logStorage').textContent = error.message;
  } finally { logsBusy = false; }
}
document.querySelector('#historyPanel').addEventListener('toggle', () => {
  if (document.querySelector('#historyPanel').open) loadErrorHistory(false);
});

setInterval(() => {
  if (document.querySelector('#historyPanel').open && !logsOlderLoaded &&
      !document.querySelector('#errorHistory details[open]') && Date.now() - lastHistoryRefresh > 10000)
    loadErrorHistory(false);
}, 10000);
setInterval(maintainHeartbeat, 400);
setInterval(poll, 1000);
poll();
</script></html>)html";

bool parseNumber(const String& text, float& value) {
  String normalized = text;
  normalized.replace(',', '.');
  char* end;
  value = strtof(normalized.c_str(), &end);
  return end != normalized.c_str() && *end == '\0' && isfinite(value);
}

void setupWeb() {
  controlToken = String(esp_random(), HEX) + String(esp_random(), HEX);
  web.on("/", HTTP_GET, []() {
    if (!requireLogin()) return;
    String html = FPSTR(CONTROL_PAGE);
    html.replace("__TOKEN__", controlToken);
    web.sendHeader("Cache-Control", "no-store");
    web.send(200, "text/html; charset=utf-8", html);
  });
  web.on("/api/uart", HTTP_GET, []() {
    if (!requireLogin()) return;
    web.sendHeader("Cache-Control", "no-store");
    web.sendHeader("Content-Disposition", "attachment; filename=klapka-uart.txt");
    web.send(200, "text/plain; charset=utf-8", UartCapture::report());
  });
  web.on("/api/logs", HTTP_GET, []() {
    if (!requireLogin()) return;
    uint32_t before = 0;
    if (web.hasArg("before")) {
      const String value = web.arg("before");
      char* end = nullptr;
      before = strtoul(value.c_str(), &end, 10);
      if (!value.length() || *end != 0) { web.send(400, "text/plain", "Nieprawidlowy numer wpisu."); return; }
    }
    const bool download = web.hasArg("download");
    uint32_t newest;
    lockMotion();
    newest = errorJournal.newest;
    unlockMotion();
    web.sendHeader("Cache-Control", "no-store");
    if (download) {
      web.sendHeader("Content-Disposition", "attachment; filename=klapka-logi.json");
      web.setContentLength(CONTENT_LENGTH_UNKNOWN);
      web.send(200, "application/json; charset=utf-8", "");
      web.sendContent("{\"timeBasis\":\"czas od startu danego uruchomienia, nie data kalendarzowa\",\"events\":[");
      bool first = true;
      for (unsigned offset = 0; offset < ERROR_LOG_CAPACITY && newest > offset; ++offset) {
        ErrorEvent event{};
        lockMotion();
        const bool found = errorJournal.copy(newest - offset, event);
        unlockMotion();
        if (!found) continue;
        JsonDocument entry;
        encodeErrorEvent(entry.to<JsonObject>(), event);
        String json;
        serializeJson(entry, json);
        if (!first) web.sendContent(",");
        web.sendContent(json);
        first = false;
        feedMainWatchdog();
      }
      web.sendContent("]}");
      web.sendContent("");
      return;
    }
    JsonDocument document;
    document["timeBasis"] = "Numer uruchomienia + czas od jego startu. Brak zegara kalendarzowego.";
    JsonArray entries = document["events"].to<JsonArray>();
    unsigned added = 0;
    uint32_t oldest = 0;
    bool hasMore = false;
    for (unsigned offset = 0; offset < ERROR_LOG_CAPACITY && newest > offset; ++offset) {
      const uint32_t sequence = newest - offset;
      if (before && sequence >= before) continue;
      ErrorEvent event{};
      lockMotion();
      const bool found = errorJournal.copy(sequence, event);
      unlockMotion();
      if (!found) continue;
      if (added == 8) { hasMore = true; break; }
      encodeErrorEvent(entries.add<JsonObject>(), event);
      oldest = sequence;
      ++added;
    }
    document["nextBefore"] = oldest;
    document["hasMore"] = hasMore;
    lockMotion();
    document["storageOK"] = errorJournal.storageReady && errorJournal.writeOK;
    document["pending"] = errorJournal.pending();
    document["writeFailures"] = errorJournal.writeFailures;
    document["corruptRecords"] = errorJournal.corruptRecords;
    unlockMotion();
    String json;
    serializeJson(document, json);
    web.send(200, "application/json; charset=utf-8", json);
  });

  web.on("/api/status", HTTP_GET, []() {
    if (!requireLogin()) return;
    JsonDocument state;
    state["uptimeSeconds"] = uint64_t(esp_timer_get_time() / 1000000);
    state["resetReason"] = resetReasonText();
    state["bootId"] = bootId;
    state["ethernetDrops"] = ethernetDrops;
    state["wifiDrops"] = wifiDrops;
    state["serverRestarts"] = serverRestarts;
    state["freeHeap"] = ESP.getFreeHeap();
    state["minHeap"] = ESP.getMinFreeHeap();
    state["largestBlock"] = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
    state["mainWatchdog"] = mainWatchdog;
    lockMotion();
    state["logStorageOK"] = errorJournal.storageReady && errorJournal.writeOK;
    state["logPending"] = errorJournal.pending();
    state["logWriteFailures"] = errorJournal.writeFailures;
    state["logCorruptRecords"] = errorJournal.corruptRecords;
    state["logNewest"] = errorJournal.newest;
    state["controlWatchdog"] = controlWatchdog;
    state["controlAgeMs"] = millis() - lastControlAt;
    state["ethOnline"] = ethOnline;
    state["wifiOnline"] = wifiOnline;
    state["angle"] = angle;
    state["target"] = target;
    state["scale"] = scaleReading();
    state["scaleTarget"] = scaleTarget;
    state["scaleValid"] = encoderFresh() && calibrated;
    state["scaleZeroSaved"] = scaleZeroSaved;
    state["scaleMessage"] = scaleMessage;
    state["sensor"] = encoderFresh();
    state["uartCapture"] = true;
    state["uartCrashAvailable"] = UartCapture::available;
    state["uartCrashBytes"] = UartCapture::available ? UartCapture::saved.length : 0;
    state["uartStorageOK"] = UartCapture::storageOK && !UartCapture::importFailed;
    state["encoderRecovering"] = encoderRecovering && !motionFault;
    state["encoderFailures"] = encoderFailures;
    state["busResetCount"] = busResetCount;
    state["atTargetConfirmed"] = flapAtTarget();
    state["calibrated"] = calibrated;
    state["moving"] = moving;
    state["manual"] = manualJog;
    state["calibrating"] = calibratingMotor;
    state["calibrationText"] = calibrationText;
    state["msLeft"] = msPerDegree[0];
    state["msRight"] = msPerDegree[1];
    state["version"] = "4.6-ethernet";
    state["fault"] = motionFault;
    state["faultReason"] = motionFaultReason;
    state["faultText"] = motionFaultText;
    state["faultHint"] = motionFaultHint;
    state["faultAngle"] = faultAngle;
    state["faultTarget"] = faultTarget;
    state["faultPwm"] = faultOutputPwm;
    state["encoderText"] = encoderFaultText();
    state["pwm"] = flapOutputPwm;
    state["ready"] = driverReady;
    state["maintenance"] = maintenance;
    state["webOwner"] = flapOwner == WEB_OWNER;
    state["lift"] = liftDirection;
    state["speed"] = maxSpeed;
    state["accel"] = acceleration;
    unlockMotion();
    state["eth"] = ETH.localIP().toString();
    state["wifi"] = "wylaczone";
    String json;
    serializeJson(state, json);
    web.sendHeader("Cache-Control", "no-store");
    web.send(200, "application/json", json);
  });
  web.on("/api/control", HTTP_POST, []() {
    if (!requireLogin()) return;
    if (!validToken()) { web.send(403, "text/plain", "Odswiez strone."); return; }
    const String action = web.arg("action");
    float destination = 0, speed = 0, accel = 0;
    const bool validMove = parseNumber(web.arg("scale"), destination) && destination >= 0 && destination <= 10 &&
                           fabsf(destination * 10 - roundf(destination * 10)) < 0.001f;
    const bool validTuning = parseNumber(web.arg("speed"), speed) && speed >= 1 && speed <= 12 &&
                             parseNumber(web.arg("accel"), accel) && accel >= 1 && accel <= 120;
    bool ok = false;
    const char* responseText = "Nieznane polecenie.";
    lockMotion();
    snprintf(webPeer, sizeof(webPeer), "%s", web.client().remoteIP().toString().c_str());
    if (action == "stop") {
      journalEvent(0, 214, "Otrzymano polecenie STOP obu napedow przez WWW.", "Zatrzymanie na polecenie operatora, nie blad komunikacji.", -1);
      haltAll();
      responseText = "Zatrzymano oba napedy. Opis ostatniego bledu pozostaje widoczny.";
      ok = true;
    } else if (action == "heartbeat") {
      if (flapOwner == WEB_OWNER && !manualJog) flapAt = millis();
      responseText = "OK";
      ok = true;
    } else if (maintenance) {
      responseText = "Trwa aktualizacja OTA. Sterowanie zostalo zatrzymane.";
    } else if (!driverReady) {
      responseText = "Wyjscia silnikow nie sa gotowe. Sprawdz komunikat bledu na stronie.";
    } else if (action == "jogstop") {
      if (manualJog && flapOwner == WEB_OWNER) { stopFlap(); flapOwner = NO_OWNER; }
      responseText = "Test zatrzymany.";
      ok = true;
    } else if (action == "calleft" || action == "calright") {
      if (moving || liftCommand) responseText = "Najpierw STOP obu napedow.";
      else if (!encoderFresh()) responseText = encoderFaultText();
      else if (calibrated && ((action == "calright" && position + 8 > fmaxf(0, scaleSpan)) ||
                             (action == "calleft" && position - 8 < fminf(0, scaleSpan))))
        responseText = "Brak wolnego miejsca w zapisanym zakresie na test impulsow.";
      else {
        clearMotionFault();
        calDirection = action == "calright" ? 1 : -1;
        calStart = position;
        calOffPosition = position;
        calCoast = 0;
        calPulses = 0;
        calPowered = true;
        calPhaseAt = moveStarted = millis();
        calibratingMotor = moving = true;
        calibrationText = "Kalibracja: 3 impulsy po 150 ms przy mocy 100%.";
        flapOwner = WEB_OWNER;
        flapUsesEthernet = web.client().localIP() == ethernetIP;
        flapAt = millis();
        driveFull(calDirection);
        responseText = calibrationText;
        ok = true;
      }
    } else if (action == "jog") {
      float direction = 0, power = 0;
      const bool validJog = parseNumber(web.arg("direction"), direction) &&
          (direction == 1 || direction == -1) &&
          parseNumber(web.arg("power"), power) && power >= 1 && power <= 100;
      if (!validJog) responseText = "Test: kierunek -1 lub 1, moc 1..100%.";
      else if (moving && !(manualJog && flapOwner == WEB_OWNER && jogDirection == int(direction)))
        responseText = "Najpierw STOP przed zmiana trybu lub kierunku.";
      else if (!manualJog && jogDirection && jogDirection != int(direction) && millis() - jogStopped < 700)
        responseText = "Odczekaj chwile przed zmiana kierunku.";
      else {
        if (!manualJog) {
          flapOff();
          clearMotionFault();
          jogStarted = millis();
          jogDirection = int(direction);
        }
        manualJog = moving = true;
        flapOwner = WEB_OWNER;
        flapUsesEthernet = web.client().localIP() == ethernetIP;
        jogAt = flapAt = millis();
        const bool forward = (direction > 0) != MOTOR_REVERSE;
        const int pwm = 255;
        analogWrite(forward ? FLAP_B : FLAP_A, 0);
        analogWrite(forward ? FLAP_A : FLAP_B, pwm);
        flapOutputPwm = pwm;
        responseText = "Test bez enkodera: maksymalnie 10 sekund.";
        ok = true;
      }
    } else if (action == "move") {
      if (!validMove) responseText = "Wpisz pozycje od 0 do 10, co 0,1.";
      else if (moving) responseText = "Klapka jest w ruchu. Zatrzymaj ja przed zadaniem nowej pozycji.";
      else if (!calibrated) responseText = "Zapisz oba konce skali: najpierw 0, nastepnie 10.";
      else if (!encoderFresh()) responseText = encoderFaultText();
      else {
        ok = startFlap(destination, WEB_OWNER, web.client().localIP() == ethernetIP);
        if (ok) journalEvent(0, 211, "Przyjeto polecenie pozycji klapki przez WWW.",
          "Cel i adres klienta sa w szczegolach.", -1);
        responseText = ok ? "Przyjeto pozycje. Ruch i ewentualny blad sa pokazywane powyzej." : encoderFaultText();
      }
    } else if (action == "tune") {
      if (!validTuning) responseText = "Predkosc musi wynosic 1..12 stopni/s, przyspieszenie 1..120 stopni/s^2.";
      else if (moving) responseText = "Zatrzymaj klapke przed zmiana parametrow.";
      else {
        maxSpeed = speed;
        acceleration = accel;
        responseText = "Zastosowano parametry.";
        ok = true;
      }
    } else if (action == "save") {
      if (moving) responseText = "Zatrzymaj klapke przed zapisem parametrow.";
      else {
        ok = saveTuning();
        responseText = ok ? "Parametry zapisane w pamieci." : "Nie udalo sie zapisac parametrow w pamieci NVS.";
      }
    } else if (action == "zero" || action == "ten") {
      if (moving || liftCommand) responseText = "Zatrzymaj oba napedy przed zapisem punktu skali.";
      else {
        if (!readEncoder()) responseText = encoderFaultText();
        else {
          ok = action == "zero" ? saveScaleZero() : saveScaleTen();
          responseText = motionFault == 3 ? motionFaultText : scaleMessage;
        }
      }
    }

    unlockMotion();
    web.send(ok ? 200 : 409, "text/plain; charset=utf-8", responseText);
  });
  web.on("/update", HTTP_GET, []() {
    if (!requireLogin()) return;
    String page = F("<!doctype html><meta charset='utf-8'><meta name='viewport' content='width=device-width'><title>OTA suszarni</title><h1>Aktualizacja WT32</h1><p>Wybierz plik aplikacji .ino.bin. Rozpoczecie zatrzymuje oba napedy.</p><form method='POST' enctype='multipart/form-data' action='/update?token=");
    page += controlToken;
    page += F("'><input type='file' name='firmware' accept='.bin' required><button>Wgraj</button></form><p><a href='/'>Sterowanie</a></p>");
    web.sendHeader("Cache-Control", "no-store");
    web.send(200, "text/html; charset=utf-8", page);
  });
  web.on("/update", HTTP_POST, []() {
    if (!requireLogin()) return;
    if (!validToken()) { web.send(403, "text/plain", "Odswiez strone OTA."); return; }
    if (uploadAccepted && uploadSucceeded && !uploadFailed) {
      lockMotion();
      journalEvent(0, 172, "Plik OTA zapisany i zatwierdzony. Zaplanowano restart.", "Po restarcie sprawdz wersje programu.", -1);
      unlockMotion();
      rebootPending = true;
      rebootAt = millis();
      web.sendHeader("Connection", "close");
      web.send(200, "text/plain", "OK. Restart sterownika.");
    } else {
      if (Update.isRunning()) Update.abort();
      endFailedMaintenance();
      web.send(500, "text/plain", "Aktualizacja nieudana. Napedy zatrzymane. Wyslij nowe polecenie po sprawdzeniu sterownika.");
    }
  }, []() {
    feedMainWatchdog();
    HTTPUpload& upload = web.upload();
    if (upload.status == UPLOAD_FILE_START) {
      uploadAccepted = authenticated() && validToken();
      uploadFailed = true;
      uploadSucceeded = false;
      if (!uploadAccepted) return;
      beginMaintenance();
      uploadFailed = !upload.filename.endsWith(".bin") || !Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH);
    } else if (upload.status == UPLOAD_FILE_WRITE && uploadAccepted) {
      otaLastByte = millis();
      if (!uploadFailed && Update.write(upload.buf, upload.currentSize) != upload.currentSize) uploadFailed = true;
    } else if (upload.status == UPLOAD_FILE_END && uploadAccepted) {
      otaLastByte = millis();
      uploadSucceeded = !uploadFailed && Update.end(true);
      if (!uploadSucceeded && Update.isRunning()) Update.abort();
      uploadFailed = !uploadSucceeded;
    } else if (upload.status == UPLOAD_FILE_ABORTED && uploadAccepted) {
      if (Update.isRunning()) Update.abort();
      uploadFailed = true;
      uploadSucceeded = false;
      endFailedMaintenance();
    }
  });
  web.onNotFound([]() { web.sendHeader("Connection", "close"); web.send(404, "text/plain", "Nie znaleziono."); });
}

// Ethernet-only diagnostic build: never start or reconnect the Wi-Fi radio.
void setupWifi() {
  WiFi.mode(WIFI_OFF);
}

void serviceWifi() {
  // Intentionally disabled, including background reconnect attempts.
}

void serviceSerial() {
  for (unsigned budget = 0; budget < 32 && Serial.available(); ++budget) {
    const char value = Serial.read();
    if (value == '\r' || value == '\n') {
      if (inputOverflow) Serial.println("Za dluga komenda.");
      else if (inputLength) {
        input[inputLength] = '\0';
        char* line = input;
        while (*line && isspace(static_cast<unsigned char>(*line))) ++line;
        size_t length = strlen(line);
        while (length && isspace(static_cast<unsigned char>(line[length - 1]))) line[--length] = '\0';
        for (size_t i = 0; i < length; ++i) line[i] = toupper(static_cast<unsigned char>(line[i]));
        lockMotion();
        if (!strcmp(line, "STOP")) haltAll();
        else if (!strcmp(line, "STATUS")) printStatus();
        else if (!strcmp(line, "ZERO") && liftCommand) Serial.println("Najpierw zatrzymaj rynne.");
        else if (!maintenance && (!moving || flapOwner == USB_OWNER)) {
          if (!strcmp(line, "SAVE")) Serial.println(saveTuning() ? "Zapisano parametry." : "Blad zapisu.");
          else {
            motionCommand(line);
            if (moving) flapOwner = USB_OWNER;
          }
        } else Serial.println("Odrzucono: ruch innego klienta lub aktualizacja OTA.");
        unlockMotion();
      }
      inputLength = 0;
      inputOverflow = false;
    } else if (inputLength < sizeof(input) - 1) input[inputLength++] = value;
    else inputOverflow = true;
  }
}

void setup() {
  wt32_uart_capture_link_anchor();
  const int pins[] = {FLAP_A, FLAP_B, LIFT_A, LIFT_B};
  for (int pin : pins) { digitalWrite(pin, LOW); pinMode(pin, OUTPUT); }
  Serial.begin(115200);
  gpio_pullup_en(GPIO_NUM_3); // Quiet RX0 without detaching the UART peripheral.
  UartCapture::begin(); // Persist a previous panic only after reboot, with motors off.
  bootId = esp_random();
  UartCapture::currentBootId = bootId;
  Serial.println(resetReasonText());
  motionMutex = xSemaphoreCreateMutex();
  if (!motionMutex) { Serial.println("Blad mutex. Napedy wylaczone."); for (;;) delay(1000); }
  bool pwmOK = true;
  for (int pin : pins) if (!ledcAttach(pin, 2000, 8)) pwmOK = false;
  haltAll();
  Wire.begin(17, 5);
  Wire.setClock(100000);
  Wire.setTimeOut(20);
  settings.begin("flap-test", false);
  loadScaleCalibration();
  float tuning[2];
  if (settings.getBytes("tuning", tuning, sizeof(tuning)) == sizeof(tuning) &&
      isfinite(tuning[0]) && tuning[0] >= 1 && tuning[0] <= 12 &&
      isfinite(tuning[1]) && tuning[1] >= 1 && tuning[1] <= 120) {
    maxSpeed = tuning[0];
    acceleration = tuning[1];
  }
  float motorcal[4];
  if (settings.getBytes("motorcal", motorcal, sizeof(motorcal)) == sizeof(motorcal)) {
    bool valid = true;
    for (int i = 0; i < 4; ++i) if (!isfinite(motorcal[i])) valid = false;
    if (valid && motorcal[0] >= 5 && motorcal[0] <= 5000 &&
        motorcal[1] >= 5 && motorcal[1] <= 5000 &&
        motorcal[2] >= 0 && motorcal[2] <= 3 && motorcal[3] >= 0 && motorcal[3] <= 3) {
      msPerDegree[0] = motorcal[0]; msPerDegree[1] = motorcal[1];
      stopLead[0] = motorcal[2]; stopLead[1] = motorcal[3];
      calibrationText = "Wczytano zapisana kalibracje napedu.";
    }
  }
  const bool rtcTraceValid = rtcLogMagic == TRACE_MAGIC;
  const uint32_t previousNetStage = rtcTraceValid ? rtcNetworkStage : 0;
  const uint32_t previousCtrlStage = rtcLogMagic == TRACE_MAGIC ? rtcControlStage : 0;
  rtcLogMagic = TRACE_MAGIC;
  rtcNetworkStage = rtcControlStage = 0;
  errorJournal.begin();
  journalInitialized = true;
  char resetHint[192];
  const esp_reset_reason_t reset = esp_reset_reason();
  const bool warmTrace = rtcTraceValid && reset != ESP_RST_POWERON && reset != ESP_RST_BROWNOUT &&
                        previousNetStage <= 9 && previousCtrlStage <= 4;
  if (warmTrace)
    snprintf(resetHint, sizeof(resetHint), "Ostatni etap przed restartem: siec=%s; silniki=%s. Slad RTC nie jest pelnym backtrace.",
      networkStageName(previousNetStage), controlStageName(previousCtrlStage));
  else snprintf(resetHint, sizeof(resetHint), "Po odlaczeniu zasilania nie da sie ustalic ostatniej instrukcji. Sprawdz wczesniejsze zapisane zdarzenia.");
  journalEvent(reset == ESP_RST_POWERON || reset == ESP_RST_SW ? 0 : 2,
               uint16_t(300 + int(reset)), resetReasonText(), resetHint, -1);
  lastJournalWriteAt = millis() - 500;
  serviceErrorJournal();
  applyEncoderReading(acquireEncoderReading(), millis());
  driverReady = pwmOK;
  if (!pwmOK) recordMotionFault(1, 13, "Nie udalo sie uruchomic wyjsc PWM.", "Sprawdz wybor plytki i konfiguracje GPIO. Napedy pozostaja zatrzymane.");
  setupWatchdog();
  if (!mainWatchdog) journalEvent(2, 171, "Nie udalo sie uruchomic watchdoga zadania sieciowego.", "Sprawdz diagnostyke; automatyczny restart zawieszonego zadania nie jest potwierdzony.", -1);
  if (xTaskCreatePinnedToCore(controlTask, "motion", 8192, nullptr, 2, nullptr, 1) != pdPASS) {
    driverReady = false;
    haltAll();
    recordMotionFault(1, 14, "Nie udalo sie uruchomic zadania sterowania silnikami.", "Sprawdz zasilanie i uruchom sterownik ponownie. Napedy pozostaja zatrzymane.");
    Serial.println("Blad zadania sterowania. Napedy wylaczone.");
  }
  Network.begin();
  if (!ETH.begin(ETH_PHY_LAN8720, 1, 23, 18, 16, ETH_CLOCK_GPIO0_IN)) Serial.println("Blad Ethernet.");
  ETH.setHostname("suszarnia-klapka");
  if (!ETH.config(ethernetIP, gatewayIP, subnet)) Serial.println("Blad statycznego IP.");
  setupWifi();
  setupWeb();
  if (passwordConfigured()) {
    ArduinoOTA.setHostname("suszarnia-klapka");
    ArduinoOTA.setPassword(DRYER_BOOTSTRAP_OTA_PASSWORD);
    ArduinoOTA.onStart([]() { beginMaintenance(); Serial.println("Arduino OTA: start."); });
    ArduinoOTA.onProgress([](unsigned int, unsigned int) { feedMainWatchdog(); });
    ArduinoOTA.onEnd([]() { Serial.println("Arduino OTA: gotowe."); });
    ArduinoOTA.onError([](ota_error_t error) {
      lockMotion();
      journalEvent(2, uint16_t(180 + error), "ArduinoOTA zwrocilo blad.",
        error == OTA_AUTH_ERROR ? "Nieudane uwierzytelnienie OTA." :
        error == OTA_BEGIN_ERROR ? "Nie udalo sie rozpoczac zapisu OTA." :
        error == OTA_CONNECT_ERROR ? "Nie udalo sie nawiazac polaczenia OTA." :
        error == OTA_RECEIVE_ERROR ? "Blad odbioru danych OTA." : "Nie udalo sie zakonczyc OTA.",
        -1);
      unlockMotion();
      endFailedMaintenance();
      Serial.println("Arduino OTA: blad.");
    });
  }
  Serial.println("WT32 L298N + AS5600 v4.6 Ethernet / 192.168.1.13:502 unit 1 / WWW i OTA port 80");
  Serial.println("AS5600 SDA17 SCL5; L298N IN1=32 IN2=33 IN3=14 IN4=4.");
  Serial.println("Skala 0-10: kalibracja przez WWW. UART 115200 tylko do diagnostyki TX; komendy RX wylaczone.");
}

void loop() {
  UartCapture::lastLoopMs = millis();
  rtcNetworkStage = 1;
  feedMainWatchdog();
  const bool ethernet = ETH.hasIP() && ETH.linkUp();
  const bool wireless = false; // Wi-Fi deliberately disabled.
  rtcNetworkStage = 2;
  lockMotion();
  ethOnline = ethernet;
  wifiOnline = wireless;
  const bool busy = maintenance;
  if (moving && !manualJog && flapOutputPwm && !encoderFresh()) {
    recordMotionFault(1, 1, "Wylaczono PWM: brak swiezego odczytu enkodera przez 100 ms.",
      "Niezalezny nadzor petli sieciowej wykryl przeterminowana pozycje. Sprawdz I2C i dziennik.");
    stopFlap();
    flapOwner = NO_OWNER;
  }
  unlockMotion();
  rtcNetworkStage = 3;
  if (!busy && !rebootPending) serviceNetworkLifecycle(ethernet, wireless);
  rtcNetworkStage = 4;
  if (!busy && !rebootPending) serviceModbus();
  rtcNetworkStage = 6;
  // UART TX stays available for logs/panic capture. RX commands are disabled.
  serviceWifi();
  rtcNetworkStage = 7;
  if (otaStarted && !busy && !rebootPending) ArduinoOTA.handle();
  rtcNetworkStage = 5;
  if (serverStarted && !rebootPending) web.handleClient();
  lockMotion();
  const bool timedOut = maintenance && !rebootPending && millis() - otaLastByte > 30000;
  unlockMotion();
  if (timedOut) {
    if (Update.isRunning()) Update.abort();
    endFailedMaintenance();
  }
  if (rebootPending && millis() - rebootAt >= 1000) {
    lockMotion(); haltAll(); unlockMotion();
    ESP.restart();
  }
  rtcNetworkStage = 8;
  serviceErrorJournal();
  feedMainWatchdog();
  rtcNetworkStage = 9;
  delay(1);
}


