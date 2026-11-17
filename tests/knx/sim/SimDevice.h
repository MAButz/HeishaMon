// A simulated HeishaMon on a simulated KNX bus: the firmware's HeishaKnx
// module and the thelsing stack, running on SimPlatform.
#pragma once

#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "HeishaKnx.h"
#include "KnxPeer.h"
#include "SimPlatform.h"

class SimDevice {
  public:
    static const uint16_t PEER_ADDRESS = 0x1105; // 1.1.5, the "other device" on the bus

    SimPlatform platform;
    HeishaKnx knx;

    // commands the bus triggered: (command name, value) as HeishaMon would execute them
    static std::vector<std::pair<std::string, std::string>> &commands() {
      static std::vector<std::pair<std::string, std::string>> list;
      return list;
    }
    static std::vector<std::string> &log() {
      static std::vector<std::string> list;
      return list;
    }

    SimDevice() : platform(HeishaKnx::tableMemorySize()), knx(platform, onCommand, onLog) {}

    // Let time pass in 1 ms steps, running the device loop like the firmware does.
    void run(uint32_t ms) {
      for (uint32_t i = 0; i < ms; i++) {
        knx.loop();
        simClockAdvance(1);
      }
      knx.loop();
    }

    // A HeishaMon value changed, by topic name.
    bool publish(const char *name, const char *value) {
      uint16_t id;
      if (!heishaKnxResolve(false, name, &id)) {
        return false;
      }
      knx.publish(id, value);
      return true;
    }

    // Telegrams the device sent since the last call.
    std::vector<KnxTelegram> sent() {
      std::vector<KnxTelegram> telegrams;
      for (; _seen < platform.fromDevice.size(); _seen++) {
        telegrams.push_back(knxpeer::parse(platform.fromDevice[_seen]));
      }
      return telegrams;
    }

    // Another bus device sends a telegram.
    void peerWrite(uint16_t ga, const std::vector<uint8_t> &data, bool shortData = false, uint16_t source = PEER_ADDRESS) {
      platform.toDevice.push_back(knxpeer::routingIndication(source, ga, KnxTelegram::Write, data, shortData));
    }
    void peerRead(uint16_t ga) {
      platform.toDevice.push_back(knxpeer::routingIndication(PEER_ADDRESS, ga, KnxTelegram::Read, {}, false));
    }

  private:
    size_t _seen = 0;

    static void onCommand(uint16_t id, const char *value) {
      char name[48] = "?";
      heishaKnxName(id, name, sizeof(name));
      commands().push_back({ name, value });
    }
    static void onLog(const char *message) {
      log().push_back(message);
    }
};

inline uint16_t GA(const char *text) {
  uint16_t ga = 0;
  heishaKnxParseGA(text, &ga);
  return ga;
}
