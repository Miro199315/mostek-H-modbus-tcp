#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <stddef.h>
#include <string.h>

// Fixed-format, bounded journal. Call RAM operations under the motor mutex.
// Flash write is deliberately split out so it never holds that mutex.
constexpr unsigned ERROR_LOG_CAPACITY = 16;
constexpr uint32_t ERROR_LOG_MAGIC = 0x464C4731;
struct ErrorEvent {
  uint32_t magic, sequence, bootId, bootNumber;
  uint64_t uptimeMs, lastUptimeMs;
  uint32_t heartbeatAgeMs, rxAgeMs, encoderAgeMs, rxBytes, frames, freeHeap;
  float scale, target;
  uint16_t code, repeats, raw, pwm, flags, buffered, address, count;
  int16_t owner, i2cTx;
  uint8_t severity, i2cRegister, i2cExpected, i2cReceived, encoderStatus, encoderError;
  uint8_t function, unit, networkStage, controlStage;
  char peer[20], message[176], hint[192];
  uint32_t checksum;
};

uint32_t errorEventChecksum(const ErrorEvent& event) {
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(&event);
  uint32_t hash = 2166136261UL;
  for (size_t i = 0; i < offsetof(ErrorEvent, checksum); ++i) hash = (hash ^ bytes[i]) * 16777619UL;
  return hash;
}

class ErrorJournal {
 public:
  ErrorEvent records[ERROR_LOG_CAPACITY]{};
  bool dirty[ERROR_LOG_CAPACITY]{};
  Preferences storage;
  bool storageReady = false, writeOK = false;
  uint32_t newest = 0, bootNumber = 1, writeFailures = 0, corruptRecords = 0;

  bool begin() {
    storageReady = storage.begin("flap-errors", false);
    writeOK = storageReady;
    if (!storageReady) return false;
    uint32_t previousBoot = 0;
    for (unsigned i = 0; i < ERROR_LOG_CAPACITY; ++i) {
      char key[8]; snprintf(key, sizeof(key), "e%02u", i);
      ErrorEvent event{};
      const size_t size = storage.getBytesLength(key);
      if (!size) continue;
      if (size != sizeof(event) ||
          storage.getBytes(key, &event, sizeof(event)) != sizeof(event) ||
          event.magic != ERROR_LOG_MAGIC || !event.sequence ||
          (event.sequence - 1) % ERROR_LOG_CAPACITY != i ||
          event.checksum != errorEventChecksum(event)) { ++corruptRecords; continue; }
      // Never pass untrusted flash strings to a JSON/printf C-string reader.
      event.peer[sizeof(event.peer)-1] = 0;
      event.message[sizeof(event.message)-1] = 0;
      event.hint[sizeof(event.hint)-1] = 0;
      records[i] = event;
      if (event.sequence > newest) newest = event.sequence;
      if (event.bootNumber > previousBoot) previousBoot = event.bootNumber;
    }
    bootNumber = previousBoot + 1;
    return true;
  }

  void append(ErrorEvent event) {
    event.bootNumber = bootNumber;
    for (unsigned i = 0; i < ERROR_LOG_CAPACITY; ++i) {
      ErrorEvent& old = records[i];
      if (event.code != 210 && event.code != 211 && event.code != 214 &&
          old.sequence && old.bootId == event.bootId && old.bootNumber == event.bootNumber &&
          old.code == event.code && old.owner == event.owner &&
          strcmp(old.peer, event.peer) == 0 && strcmp(old.message, event.message) == 0 &&
          event.uptimeMs >= old.lastUptimeMs && event.uptimeMs - old.lastUptimeMs <= 10000) {
        if (old.repeats < 65535) ++old.repeats;
        old.lastUptimeMs = event.uptimeMs;
        if (event.severity > old.severity) old.severity = event.severity;
        old.checksum = errorEventChecksum(old);
        dirty[i] = true;
        return;
      }
    }
    event.magic = ERROR_LOG_MAGIC;
    event.sequence = ++newest;
    event.bootNumber = bootNumber;
    event.repeats = 1;
    event.lastUptimeMs = event.uptimeMs;
    event.checksum = errorEventChecksum(event);
    const unsigned slot = (event.sequence - 1) % ERROR_LOG_CAPACITY;
    records[slot] = event;
    dirty[slot] = true;
  }

  unsigned pending() const {
    unsigned count = 0;
    for (bool value : dirty) if (value) ++count;
    return count;
  }

  bool copy(uint32_t sequence, ErrorEvent& event) const {
    if (!sequence) return false;
    const auto& stored = records[(sequence - 1) % ERROR_LOG_CAPACITY];
    if (stored.sequence != sequence) return false;
    event = stored;
    return true;
  }

  bool nextPending(ErrorEvent& event, uint64_t nowMs) const {
    if (!storageReady) return false;
    uint32_t first = 0;
    for (unsigned i = 0; i < ERROR_LOG_CAPACITY; ++i) {
      const auto& item = records[i];
      // Persist first occurrence promptly; coalesced counters wait for a quiet period.
      if (dirty[i] && (item.repeats == 1 || nowMs - item.lastUptimeMs >= 2000) &&
          (!first || item.sequence < first)) first = item.sequence;
    }
    return copy(first, event);
  }

  bool write(const ErrorEvent& event) {
    char key[8]; snprintf(key, sizeof(key), "e%02u", unsigned((event.sequence-1) % ERROR_LOG_CAPACITY));
    return storage.putBytes(key, &event, sizeof(event)) == sizeof(event);
  }

  void acknowledge(const ErrorEvent& event, bool success) {
    writeOK = success;
    if (!success) { ++writeFailures; return; }
    const unsigned slot = (event.sequence - 1) % ERROR_LOG_CAPACITY;
    if (records[slot].sequence == event.sequence && records[slot].checksum == event.checksum) dirty[slot] = false;
  }
};
