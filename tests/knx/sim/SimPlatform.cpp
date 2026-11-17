#include "SimPlatform.h"
#include "SimUdp.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <stdexcept>

// ---- clock and the Arduino-style functions the stack expects --------------------

static uint32_t clockMs = 0;
static bool clockRealtime = false;
static const auto clockStart = std::chrono::steady_clock::now();

void simClockSet(uint32_t ms) { clockMs = ms; }
void simClockAdvance(uint32_t ms) { clockMs += ms; }
void simClockRealtime(bool realtime) { clockRealtime = realtime; }

uint32_t millis() {
  if (clockRealtime) {
    return (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - clockStart).count();
  }
  return clockMs;
}

void delay(uint32_t ms) { simClockAdvance(ms); }
void delayMicroseconds(unsigned int) {}
void pinMode(uint32_t, uint32_t) {}
void digitalWrite(uint32_t, uint32_t) {}
uint32_t digitalRead(uint32_t) { return 0; }
typedef void (*voidFuncPtr)(void);
void attachInterrupt(uint32_t, voidFuncPtr, uint32_t) {}

// ---- platform ---------------------------------------------------------------------

SimPlatform::SimPlatform(size_t tableMemorySize) : _tableMemory(tableMemorySize, 0) {}

SimPlatform::~SimPlatform() {
  simUdpClose(_socket);
}

uint32_t SimPlatform::currentIpAddress() { return 0xC0A80132; } // 192.168.1.50
uint32_t SimPlatform::currentSubnetMask() { return 0xFFFFFF00; }
uint32_t SimPlatform::currentDefaultGateway() { return 0xC0A80101; }
void SimPlatform::macAddress(uint8_t *data) {
  static const uint8_t mac[6] = { 0x02, 0x00, 0x48, 0x4D, 0x00, 0x01 };
  memcpy(data, mac, sizeof(mac));
}
uint32_t SimPlatform::uniqueSerialNumber() { return 0x484D0001; }

void SimPlatform::restart() { throw std::runtime_error("KNX stack requested a restart"); }
void SimPlatform::fatalError() { throw std::runtime_error("KNX stack fatal error"); }

void SimPlatform::setupMultiCast(uint32_t addr, uint16_t port) {
  multicastAddress = addr;
  multicastPort = port;
  joined = true;
  if (_wantUdp && !joinUdp()) {
    fprintf(stderr, "could not join the KNX multicast group on this computer\n");
  }
}

void SimPlatform::closeMultiCast() {
  joined = false;
  simUdpClose(_socket);
  _socket = -1;
}

bool SimPlatform::sendBytesMultiCast(uint8_t *buffer, uint16_t len) {
  if (!joined) {
    return false;
  }
  fromDevice.push_back(SimFrame(buffer, buffer + len));
  if (_socket >= 0) {
    simUdpSend(_socket, multicastAddress, multicastPort, buffer, len);
  }
  return true;
}

int SimPlatform::readBytesMultiCast(uint8_t *buffer, uint16_t maxLen, uint32_t &srcAddr, uint16_t &srcPort) {
  if (!joined) {
    return 0;
  }
  if (!toDevice.empty()) {
    SimFrame frame = toDevice.front();
    toDevice.pop_front();
    if (frame.size() > maxLen) {
      return 0;
    }
    memcpy(buffer, frame.data(), frame.size());
    srcAddr = 0xC0A80163; // 192.168.1.99
    srcPort = 3671;
    return (int)frame.size();
  }
  if (_socket >= 0) {
    int len = simUdpReceive(_socket, buffer, maxLen, &srcAddr, &srcPort);
    return len > 0 ? len : 0;
  }
  return 0;
}

bool SimPlatform::sendBytesUniCast(uint32_t addr, uint16_t port, uint8_t *buffer, uint16_t len) {
  if (_socket >= 0) {
    simUdpSend(_socket, addr, port, buffer, len);
  }
  return true;
}

uint8_t *SimPlatform::getEepromBuffer(uint32_t) { return _tableMemory.data(); }
void SimPlatform::commitToEeprom() {}
size_t SimPlatform::getNonVolatileMemorySize() { return _tableMemory.size(); }

bool SimPlatform::openUdp() {
  _wantUdp = true;
  return !joined || joinUdp();
}

bool SimPlatform::joinUdp() {
  if (_socket < 0) {
    _socket = simUdpJoin(multicastAddress, multicastPort);
  }
  return _socket >= 0;
}
