// Host platform for the thelsing/knx stack: a virtual clock and a virtual
// KNXnet/IP multicast "bus" (plus, for the interactive simulator, the real one).
#pragma once

#include <cstdint>
#include <deque>
#include <vector>

#include "knx/platform.h"

typedef std::vector<uint8_t> SimFrame;

// The clock behind the stack's millis(). Tests advance it by hand; the
// simulator can bind it to the wall clock.
void simClockSet(uint32_t ms);
void simClockAdvance(uint32_t ms);
void simClockRealtime(bool realtime);
uint32_t millis();

class SimPlatform : public Platform {
  public:
    explicit SimPlatform(size_t tableMemorySize);
    ~SimPlatform();

    // --- virtual bus, seen from the other bus devices ---
    std::deque<SimFrame> toDevice;    // frames waiting to be read by the device
    std::vector<SimFrame> fromDevice; // every frame the device sent
    bool joined = false;              // device is member of the multicast group
    uint32_t multicastAddress = 0;
    uint16_t multicastPort = 0;

    // Also use the real KNX multicast group of this computer's network.
    // Frames sent by the device then reach real KNX IP routers / ETS.
    bool openUdp();
    bool udpOpen() const { return _socket >= 0; }

    // --- Platform ---
    uint32_t currentIpAddress() override;
    uint32_t currentSubnetMask() override;
    uint32_t currentDefaultGateway() override;
    void macAddress(uint8_t *data) override;
    uint32_t uniqueSerialNumber() override;
    void restart() override;
    void fatalError() override;
    void setupMultiCast(uint32_t addr, uint16_t port) override;
    void closeMultiCast() override;
    bool sendBytesMultiCast(uint8_t *buffer, uint16_t len) override;
    int readBytesMultiCast(uint8_t *buffer, uint16_t maxLen, uint32_t &srcAddr, uint16_t &srcPort) override;
    bool sendBytesUniCast(uint32_t addr, uint16_t port, uint8_t *buffer, uint16_t len) override;
    uint8_t *getEepromBuffer(uint32_t size) override;
    void commitToEeprom() override;
    size_t getNonVolatileMemorySize() override;

  private:
    std::vector<uint8_t> _tableMemory;
    long long _socket = -1;
    bool _wantUdp = false;
    bool joinUdp();
};
