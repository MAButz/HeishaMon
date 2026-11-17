// knx_sim: a simulated HeishaMon with KNX on your computer.
//
// It runs the firmware's KNX module and the real thelsing/knx stack, fed by a
// small heat pump model instead of a real Panasonic heat pump. Use it to try a
// KNX configuration (/knx.txt) before it goes on a device, to script test
// scenarios, or - with --udp - as a KNX IP device in your real network that ETS,
// a KNX IP router or Home Assistant can talk to.
//
//   knx_sim scenario.txt                      run a scenario (see scenarios/)
//   knx_sim --config knx.txt                  interactive: type scenario commands
//   knx_sim --config knx.txt --udp --live     run the heat pump model on the real network
//
// Scenario commands:
//   config <line>                 a line of the KNX configuration, as in /knx.txt
//   start                         boot the device (after the config lines)
//   set <value name> <value>      the heat pump reports a value
//   write <ga> <dpt> <value>      another KNX device writes to a group address
//   read <ga>                     another KNX device asks for a value
//   wait <ms>                     let time pass
//   heatpump <seconds>            run the heat pump model for some time
//   expect write <ga> <value>     the device has sent this value to the group address
//   expect response <ga> <value>  the device has answered a read
//   expect command <name> <value> the device has executed this command
//   expect nothing                nothing else was sent or executed since the last "expect nothing"
//   show                          print all model values

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "SimDevice.h"

static bool quiet = false;
static int failures = 0;

// ---- heat pump model ------------------------------------------------------------

// A plausible, very simplified Aquarea. Values are HeishaMon topic names.
struct HeatPumpModel {
  std::map<std::string, double> v = {
    { "Heatpump_State", 1 }, { "Operating_Mode_State", 4 }, { "Force_DHW_State", 0 }, { "Quiet_Mode_Level", 0 },
    { "Holiday_Mode_State", 0 }, { "Powerful_Mode_Time", 0 }, { "Defrosting_State", 0 }, { "ThreeWay_Valve_State", 0 },
    { "Main_Inlet_Temp", 28 }, { "Main_Outlet_Temp", 30 }, { "Main_Target_Temp", 35 }, { "Outside_Temp", 4 },
    { "DHW_Temp", 44 }, { "DHW_Target_Temp", 48 }, { "Z1_Heat_Request_Temp", 0 }, { "Compressor_Freq", 0 },
    { "Pump_Flow", 0 }, { "Heat_Power_Production", 0 }, { "Heat_Power_Consumption", 0 },
    { "DHW_Power_Production", 0 }, { "DHW_Power_Consumption", 0 },
  };

  // a command as HeishaMon would send it to the heat pump
  void command(const std::string &name, double value) {
    static const std::map<std::string, std::string> direct = {
      { "SetHeatpump", "Heatpump_State" }, { "SetOperationMode", "Operating_Mode_State" },
      { "SetForceDHW", "Force_DHW_State" }, { "SetQuietMode", "Quiet_Mode_Level" },
      { "SetHolidayMode", "Holiday_Mode_State" }, { "SetPowerfulMode", "Powerful_Mode_Time" },
      { "SetDHWTemp", "DHW_Target_Temp" }, { "SetZ1HeatRequestTemperature", "Z1_Heat_Request_Temp" },
      { "SetForceDefrost", "Defrosting_State" },
    };
    auto target = direct.find(name);
    if (target != direct.end()) {
      v[target->second] = (name == "SetPowerfulMode") ? value * 30 : value;
    }
  }

  static double approach(double value, double target, double step) {
    if (std::fabs(target - value) <= step) {
      return target;
    }
    return value + (target > value ? step : -step);
  }

  // one second of heat pump life
  void step() {
    bool on = v["Heatpump_State"] != 0;
    int mode = (int)v["Operating_Mode_State"];
    bool dhwAllowed = mode >= 3 && mode != 7; // 3 = DHW only, 4.. = with DHW
    bool heatAllowed = mode != 3;
    bool wantDhw = on && (v["Force_DHW_State"] != 0 || (dhwAllowed && v["DHW_Temp"] < v["DHW_Target_Temp"] - 5));
    bool dhwRunning = on && (wantDhw || (v["ThreeWay_Valve_State"] != 0 && v["DHW_Temp"] < v["DHW_Target_Temp"]));
    bool heating = on && heatAllowed && !dhwRunning;

    v["ThreeWay_Valve_State"] = dhwRunning ? 1 : 0;
    v["Main_Target_Temp"] = 35 + v["Z1_Heat_Request_Temp"];
    double frequency = dhwRunning ? 62 : (heating ? 38 : 0);
    if (v["Quiet_Mode_Level"] > 0 && frequency > 0) {
      frequency -= 6 * v["Quiet_Mode_Level"];
    }
    v["Compressor_Freq"] = approach(v["Compressor_Freq"], frequency, 4);
    v["Pump_Flow"] = (dhwRunning || heating) ? 16.5 : 0;

    if (dhwRunning) {
      v["DHW_Temp"] = approach(v["DHW_Temp"], v["DHW_Target_Temp"], 0.25);
      v["Main_Outlet_Temp"] = approach(v["Main_Outlet_Temp"], v["DHW_Temp"] + 6, 0.5);
      if (v["DHW_Temp"] >= v["DHW_Target_Temp"]) {
        v["Force_DHW_State"] = 0; // the one-time charge is done
      }
    } else {
      v["DHW_Temp"] = approach(v["DHW_Temp"], 20, 0.002);
      v["Main_Outlet_Temp"] = approach(v["Main_Outlet_Temp"], heating ? v["Main_Target_Temp"] : 22, 0.25);
    }
    v["Main_Inlet_Temp"] = approach(v["Main_Inlet_Temp"], v["Main_Outlet_Temp"] - (v["Compressor_Freq"] > 0 ? 4 : 0), 0.25);

    double electric = std::round(v["Compressor_Freq"] * 22);
    v["Heat_Power_Consumption"] = heating ? electric : 0;
    v["Heat_Power_Production"] = heating ? std::round(electric * 3.8) : 0;
    v["DHW_Power_Consumption"] = dhwRunning ? electric : 0;
    v["DHW_Power_Production"] = dhwRunning ? std::round(electric * 2.9) : 0;
  }
};

// ---- simulator ----------------------------------------------------------------

struct Simulator {
  SimDevice dev;
  HeatPumpModel model;
  HeishaKnxConfig cfg;
  bool started = false;
  std::vector<KnxTelegram> telegrams; // sent since the last expect
  size_t commandsSeen = 0;            // commands handed to the model
  size_t commandsChecked = 0;         // commands consumed by expect
  size_t logSeen = 0;

  const HeishaKnxEntry *entryFor(uint16_t ga) const {
    for (uint8_t i = 0; i < cfg.txCount; i++) {
      if (cfg.tx[i].ga == ga) return &cfg.tx[i];
    }
    for (uint8_t i = 0; i < cfg.rxCount; i++) {
      if (cfg.rx[i].ga == ga) return &cfg.rx[i];
    }
    return nullptr;
  }

  std::string valueOf(const KnxTelegram &t) const {
    const HeishaKnxEntry *entry = entryFor(t.destination);
    return entry != nullptr ? knxpeer::decode(entry->dptMain, entry->dptSub, t.data) : "?";
  }

  void monitor(const char *direction, const KnxTelegram &t) const {
    if (quiet) {
      return;
    }
    static const char *services[] = { "read", "response", "write", "other" };
    const HeishaKnxEntry *entry = entryFor(t.destination);
    char name[48] = "";
    char detail[96] = "";
    if (entry != nullptr && t.service != KnxTelegram::Read) {
      heishaKnxName(entry->id, name, sizeof(name));
      snprintf(detail, sizeof(detail), "  %s = %s  (DPT %u.%03u)", name, valueOf(t).c_str(), (unsigned)entry->dptMain, (unsigned)entry->dptSub);
    } else if (entry != nullptr) {
      heishaKnxName(entry->id, name, sizeof(name));
      snprintf(detail, sizeof(detail), "  %s", name);
    }
    printf("[%8.3f s] %s %-8s -> %-9s %-8s %-12s%s\n", millis() / 1000.0, direction,
           knxpeer::individualAddress(t.source).c_str(), knxpeer::groupAddress(t.destination).c_str(),
           services[t.service], knxpeer::hex(t.data).c_str(), detail);
  }

  // collect what the device did, print it, and let commands reach the heat pump model
  void collect() {
    for (const KnxTelegram &t : dev.sent()) {
      monitor("HeishaMon", t);
      telegrams.push_back(t);
    }
    auto &commands = SimDevice::commands();
    for (; commandsSeen < commands.size(); commandsSeen++) {
      if (!quiet) {
        printf("[%8.3f s] HeishaMon executes %s %s\n", millis() / 1000.0, commands[commandsSeen].first.c_str(), commands[commandsSeen].second.c_str());
      }
      model.command(commands[commandsSeen].first, atof(commands[commandsSeen].second.c_str()));
    }
    auto &log = SimDevice::log();
    for (; logSeen < log.size(); logSeen++) {
      if (!quiet) {
        printf("[%8.3f s] %s\n", millis() / 1000.0, log[logSeen].c_str());
      }
    }
  }

  void publishModel() {
    char value[32];
    for (const auto &entry : model.v) {
      snprintf(value, sizeof(value), "%g", entry.second);
      dev.publish(entry.first.c_str(), value);
    }
  }

  void run(uint32_t ms) {
    for (uint32_t i = 0; i < ms; i++) {
      dev.run(1);
      collect();
    }
  }

  void heatpump(uint32_t seconds) {
    for (uint32_t s = 0; s < seconds; s++) {
      model.step();
      publishModel();
      run(1000);
    }
  }

  bool fail(const std::string &message) {
    failures++;
    printf("FAIL: %s\n", message.c_str());
    return false;
  }

  bool expectTelegram(KnxTelegram::Service service, const std::string &ga, const std::string &value) {
    uint16_t address = GA(ga.c_str());
    std::string seen;
    for (size_t i = 0; i < telegrams.size(); i++) {
      if (telegrams[i].service == service && telegrams[i].destination == address) {
        std::string actual = valueOf(telegrams[i]);
        if (actual == value) {
          // found: forget it and the older telegrams of this address; other addresses stay
          for (size_t j = i + 1; j-- > 0;) {
            if (telegrams[j].service == service && telegrams[j].destination == address) {
              telegrams.erase(telegrams.begin() + j);
            }
          }
          return true;
        }
        seen += " " + actual;
      }
    }
    return fail("expected " + std::string(service == KnxTelegram::Write ? "write " : "response ") + ga + " " + value
                + (seen.empty() ? ", nothing was sent to that address" : ", sent was:" + seen));
  }

  bool expectCommand(const std::string &name, const std::string &value) {
    auto &commands = SimDevice::commands();
    std::string seen;
    for (size_t i = commandsChecked; i < commands.size(); i++) {
      if (commands[i].first == name && commands[i].second == value) {
        commandsChecked = i + 1;
        return true;
      }
      seen += " " + commands[i].first + "=" + commands[i].second;
    }
    return fail("expected command " + name + " " + value + (seen.empty() ? ", no command was executed" : ", executed was:" + seen));
  }

  bool expectNothing() {
    auto &commands = SimDevice::commands();
    bool ok = telegrams.empty() && commandsChecked == commands.size();
    if (!ok) {
      fail("expected nothing, but the device sent " + std::to_string(telegrams.size()) + " telegram(s) and executed "
           + std::to_string(commands.size() - commandsChecked) + " command(s)");
    }
    telegrams.clear();
    commandsChecked = commands.size();
    return ok;
  }

  bool start(bool udp) {
    if (started) {
      return true;
    }
    if (udp && !dev.platform.openUdp()) {
      return fail("could not open the KNX multicast socket");
    }
    try {
      if (!dev.knx.begin(cfg)) {
        return fail(std::string("KNX did not start: ") + dev.knx.lastError());
      }
    } catch (const std::exception &e) {
      return fail(e.what());
    }
    dev.knx.network(true);
    started = true;
    collect();
    return true;
  }

  bool execute(const std::string &line, bool udp) {
    std::istringstream in(line);
    std::string word, a, b, c;
    in >> word;
    if (word.empty() || word[0] == '#') {
      return true;
    }
    if (word == "config") {
      std::string rest;
      std::getline(in, rest);
      char err[96];
      if (started) {
        return fail("config must come before start");
      }
      if (!heishaKnxParseLine(cfg, rest.c_str(), heishaKnxResolve, err, sizeof(err))) {
        return fail("config" + rest + ": " + err);
      }
      return true;
    }
    if (word == "start") {
      return start(udp);
    }
    if (!started && !start(udp)) {
      return false;
    }
    if (word == "set" && (in >> a >> b)) {
      model.v[a] = atof(b.c_str());
      return dev.publish(a.c_str(), b.c_str()) || fail("unknown value " + a);
    }
    if (word == "write" && (in >> a >> b >> c)) {
      uint16_t ga = 0, sub = 0;
      uint8_t main = 0;
      bool shortData = false;
      if (!heishaKnxParseGA(a.c_str(), &ga) || !heishaKnxParseDpt(b.c_str(), &main, &sub)) {
        return fail("usage: write <group address> <dpt> <value>");
      }
      std::vector<uint8_t> data = knxpeer::encode(main, sub, c, &shortData);
      if (data.empty()) {
        return fail("the simulator can not send DPT " + b);
      }
      KnxTelegram t = knxpeer::parse(knxpeer::routingIndication(SimDevice::PEER_ADDRESS, ga, KnxTelegram::Write, data, shortData));
      monitor("KNX      ", t);
      dev.peerWrite(ga, data, shortData);
      run(20);
      return true;
    }
    if (word == "read" && (in >> a)) {
      uint16_t ga = 0;
      if (!heishaKnxParseGA(a.c_str(), &ga)) {
        return fail("usage: read <group address>");
      }
      monitor("KNX      ", knxpeer::parse(knxpeer::routingIndication(SimDevice::PEER_ADDRESS, ga, KnxTelegram::Read, {}, false)));
      dev.peerRead(ga);
      run(20);
      return true;
    }
    if (word == "wait" && (in >> a)) {
      run((uint32_t)atol(a.c_str()));
      return true;
    }
    if (word == "heatpump" && (in >> a)) {
      heatpump((uint32_t)atol(a.c_str()));
      return true;
    }
    if (word == "show") {
      for (const auto &entry : model.v) {
        printf("  %-24s %g\n", entry.first.c_str(), entry.second);
      }
      return true;
    }
    if (word == "expect" && (in >> a)) {
      run(200); // let pending telegrams out
      if (a == "nothing") {
        return expectNothing();
      }
      if (a == "write" && (in >> b >> c)) {
        return expectTelegram(KnxTelegram::Write, b, c);
      }
      if (a == "response" && (in >> b >> c)) {
        return expectTelegram(KnxTelegram::Response, b, c);
      }
      if (a == "command" && (in >> b >> c)) {
        return expectCommand(b, c);
      }
    }
    return fail("unknown scenario command: " + line);
  }
};

static int usage() {
  printf("usage: knx_sim [--quiet] [--config <knx.txt>] [--udp] [--live [seconds]] [scenario.txt]\n"
         "  --config  load a KNX configuration in the format of the device's /knx.txt\n"
         "  --udp     also join the real KNX multicast group (224.0.23.12:3671) of this computer\n"
         "  --live    run the heat pump model in real time (forever, or for the given seconds)\n"
         "  without a scenario file and without --live, scenario commands are read from the keyboard\n");
  return 2;
}

int main(int argc, char **argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  Simulator sim;
  bool udp = false, live = false;
  long liveSeconds = -1;
  std::string scenario;

  for (int i = 1; i < argc; i++) {
    std::string arg = argv[i];
    if (arg == "--quiet") {
      quiet = true;
    } else if (arg == "--udp") {
      udp = true;
    } else if (arg == "--live") {
      live = true;
      if (i + 1 < argc && atol(argv[i + 1]) > 0) {
        liveSeconds = atol(argv[++i]);
      }
    } else if (arg == "--config" && i + 1 < argc) {
      std::ifstream file(argv[++i]);
      std::stringstream text;
      text << file.rdbuf();
      char err[96];
      if (!file || !heishaKnxParseConfig(text.str().c_str(), sim.cfg, heishaKnxResolve, err, sizeof(err))) {
        printf("%s: %s\n", argv[i], file ? err : "can not read file");
        return 1;
      }
    } else if (arg[0] == '-') {
      return usage();
    } else {
      scenario = arg;
    }
  }

  if (live) {
    simClockRealtime(true);
    if (!sim.start(udp)) {
      return 1;
    }
    printf("heat pump model running%s, stop with Ctrl+C\n", udp ? " on the real KNX multicast group" : "");
    uint32_t nextStep = millis();
    const uint32_t end = millis() + (uint32_t)(liveSeconds > 0 ? liveSeconds * 1000 : 0);
    while (liveSeconds < 0 || (int32_t)(end - millis()) > 0) {
      if ((int32_t)(millis() - nextStep) >= 0) {
        nextStep += 1000;
        sim.model.step();
        sim.publishModel();
      }
      sim.dev.knx.loop();
      sim.collect();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return 0;
  }

  std::ifstream file;
  if (!scenario.empty()) {
    file.open(scenario);
    if (!file) {
      printf("can not read %s\n", scenario.c_str());
      return 1;
    }
  } else if (!quiet) {
    printf("type scenario commands (see the top of knx_sim.cpp or tests/knx/README.md), end with Ctrl+D / Ctrl+Z\n");
  }
  std::istream &in = scenario.empty() ? std::cin : file;
  std::string line;
  int lineNumber = 0;
  while (std::getline(in, line)) {
    lineNumber++;
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    int before = failures;
    sim.execute(line, udp);
    if (failures != before && !scenario.empty()) {
      printf("  at %s:%d: %s\n", scenario.c_str(), lineNumber, line.c_str());
    }
  }
  return failures == 0 ? 0 : 1;
}
