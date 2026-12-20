// Tests for HeishaMon's KNX support. They run the firmware's HeishaKnx module
// and the real thelsing/knx stack on a simulated bus (see sim/).
//
// The stack keeps state in statics, so one process can hold one KNX device.
// Every suite is therefore its own process: test_knx <suite>.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "SimDevice.h"

static int failures = 0;
static int checks = 0;

#define CHECK(condition) \
  do { \
    checks++; \
    if (!(condition)) { \
      failures++; \
      printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
    } \
  } while (0)

#define CHECK_EQ(actual, expected) \
  do { \
    checks++; \
    auto a_ = (actual); \
    auto e_ = (expected); \
    if (!(a_ == e_)) { \
      failures++; \
      printf("  FAIL %s:%d: %s\n    got:      %s\n    expected: %s\n", __FILE__, __LINE__, #actual, show(a_).c_str(), show(e_).c_str()); \
    } \
  } while (0)

static std::string show(const std::string &v) { return "\"" + v + "\""; }
static std::string show(const char *v) { return std::string("\"") + v + "\""; }
static std::string show(const std::vector<uint8_t> &v) { return knxpeer::hex(v); }
static std::string show(bool v) { return v ? "true" : "false"; }
template <class T> static std::string show(T v) { return std::to_string(v); }

typedef std::vector<uint8_t> Bytes;

static HeishaKnxConfig parse(const char *text) {
  HeishaKnxConfig cfg;
  char err[96] = "";
  if (!heishaKnxParseConfig(text, cfg, heishaKnxResolve, err, sizeof(err))) {
    printf("  FAIL: test configuration does not parse: %s\n", err);
    failures++;
  }
  return cfg;
}

static std::string parseError(const char *text) {
  HeishaKnxConfig cfg;
  char err[96] = "";
  return heishaKnxParseConfig(text, cfg, heishaKnxResolve, err, sizeof(err)) ? "" : err;
}

// ---- suite: text ---------------------------------------------------------------

static void suiteText() {
  uint16_t ga = 0, pa = 0, sub = 0;
  uint8_t main = 0;
  char buf[24];

  printf("group and individual addresses\n");
  CHECK(heishaKnxParseGA("1/2/3", &ga));
  CHECK_EQ(ga, (uint16_t)0x0A03);
  CHECK(heishaKnxParseGA("31/7/255", &ga));
  CHECK_EQ(ga, (uint16_t)0xFFFF);
  CHECK(heishaKnxParseGA("1/515", &ga)); // two level
  CHECK_EQ(ga, (uint16_t)0x0A03);
  CHECK(!heishaKnxParseGA("0/0/0", &ga));
  CHECK(!heishaKnxParseGA("32/0/1", &ga));
  CHECK(!heishaKnxParseGA("1/8/1", &ga));
  CHECK(!heishaKnxParseGA("1/2/256", &ga));
  CHECK(!heishaKnxParseGA("1/2/3/4", &ga));
  CHECK(!heishaKnxParseGA("1.2.3", &ga));
  CHECK(!heishaKnxParseGA("", &ga));
  CHECK(!heishaKnxParseGA("1/2/x", &ga));
  heishaKnxFormatGA(0x0A03, buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "1/2/3");

  CHECK(heishaKnxParsePA("1.1.250", &pa));
  CHECK_EQ(pa, (uint16_t)0x11FA);
  CHECK(heishaKnxParsePA("15.15.255", &pa));
  CHECK_EQ(pa, (uint16_t)0xFFFF);
  CHECK(!heishaKnxParsePA("16.1.1", &pa));
  CHECK(!heishaKnxParsePA("1.1", &pa));
  CHECK(!heishaKnxParsePA("1/1/1", &pa));
  heishaKnxFormatPA(0x11FA, buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "1.1.250");

  printf("datapoint types\n");
  CHECK(heishaKnxParseDpt("9.001", &main, &sub));
  CHECK_EQ((int)main, 9);
  CHECK_EQ((int)sub, 1);
  CHECK(heishaKnxParseDpt("14.056", &main, &sub));
  CHECK_EQ((int)sub, 56);
  CHECK(heishaKnxParseDpt("1", &main, &sub));
  CHECK_EQ((int)sub, 1);
  CHECK(!heishaKnxParseDpt("9.", &main, &sub));
  CHECK(!heishaKnxParseDpt("x", &main, &sub));
  CHECK(heishaKnxDptSupported(1, 1));
  CHECK(heishaKnxDptSupported(5, 1));
  CHECK(heishaKnxDptSupported(5, 10));
  CHECK(heishaKnxDptSupported(6, 10));
  CHECK(heishaKnxDptSupported(7, 1));
  CHECK(heishaKnxDptSupported(8, 1));
  CHECK(heishaKnxDptSupported(9, 1));
  CHECK(heishaKnxDptSupported(12, 1));
  CHECK(heishaKnxDptSupported(13, 1));
  CHECK(heishaKnxDptSupported(14, 56));
  CHECK(heishaKnxDptSupported(16, 0));
  CHECK(heishaKnxDptSupported(20, 102));
  CHECK(!heishaKnxDptSupported(9, 0));   // no such sub type
  CHECK(!heishaKnxDptSupported(10, 1));  // time of day: not a HeishaMon value
  CHECK(!heishaKnxDptSupported(3, 7));
  CHECK(!heishaKnxDptSupported(99, 1));

  // the complete list of supported main/sub numbers
  static const struct { uint8_t main; uint16_t first, last; } supported[] = {
    { 1, 1, 19 }, { 1, 21, 23 }, { 5, 1, 1 }, { 5, 3, 6 }, { 5, 10, 10 }, { 6, 1, 1 }, { 6, 10, 10 }, { 6, 20, 20 },
    { 7, 1, 1 }, { 7, 10, 13 }, { 7, 600, 600 }, { 8, 1, 7 }, { 8, 10, 11 }, { 9, 1, 11 }, { 9, 20, 29 }, { 12, 1, 1 },
    { 13, 1, 2 }, { 13, 10, 15 }, { 13, 100, 100 }, { 14, 0, 79 }, { 16, 0, 1 }, { 17, 1, 1 }, { 18, 1, 1 }, { 20, 0, 65535 },
  };
  int wrong = 0;
  for (unsigned int m = 0; m < 256; m++) {
    for (unsigned int s = 0; s < 65536; s++) {
      bool expected = false;
      for (const auto &range : supported) {
        expected = expected || (range.main == m && s >= range.first && s <= range.last);
      }
      if (heishaKnxDptSupported((uint8_t)m, (uint16_t)s) != expected && wrong++ < 10) {
        printf("  %u.%03u should be %s\n", m, s, expected ? "supported" : "unsupported");
      }
    }
  }
  CHECK_EQ(wrong, 0);

  printf("names from decode.h and commands.h\n");
  uint16_t id = 0;
  CHECK(heishaKnxResolve(false, "Main_Outlet_Temp", &id));
  CHECK_EQ(id, (uint16_t)HEISHA_KNX_ID(HEISHA_KNX_TABLE_TOP, 6));
  CHECK(heishaKnxResolve(false, "TOP6", &id));
  CHECK_EQ(id, (uint16_t)HEISHA_KNX_ID(HEISHA_KNX_TABLE_TOP, 6));
  CHECK(heishaKnxResolve(false, "Z1_Water_Pump", &id));
  CHECK_EQ(id, (uint16_t)HEISHA_KNX_ID(HEISHA_KNX_TABLE_OPT, 0));
  CHECK(heishaKnxResolve(false, "XTOP0", &id));
  CHECK_EQ(id, (uint16_t)HEISHA_KNX_ID(HEISHA_KNX_TABLE_XTOP, 0));
  CHECK(!heishaKnxResolve(false, "SetDHWTemp", &id)); // a command is not a value
  CHECK(!heishaKnxResolve(false, "TOP9999", &id));
  CHECK(!heishaKnxResolve(false, "NoSuchTopic", &id));
  CHECK(heishaKnxResolve(true, "SetDHWTemp", &id));
  CHECK_EQ((int)HEISHA_KNX_ID_TABLE(id), HEISHA_KNX_TABLE_CMD);
  CHECK(heishaKnxResolve(true, "SetForceDHW", &id));
  CHECK(heishaKnxResolve(true, "SetOperationMode", &id));
  CHECK(heishaKnxResolve(true, "SetSmartGridMode", &id)); // optional PCB command
  CHECK_EQ((int)HEISHA_KNX_ID_TABLE(id), HEISHA_KNX_TABLE_OPTCMD);
  CHECK(!heishaKnxResolve(true, "Main_Outlet_Temp", &id)); // a value is not a command
  CHECK(!heishaKnxResolve(true, "SetCurves", &id));        // JSON payload, not a datapoint
  CHECK(heishaKnxResolve(true, "DHWOneShot", &id));        // starts a rule instead of a heat pump command
  CHECK_EQ(id, (uint16_t)HEISHA_KNX_ID(HEISHA_KNX_TABLE_RULE, 0));
  CHECK(heishaKnxResolve(true, "Rule8", &id));
  CHECK_EQ((int)heishaKnxTableSize(HEISHA_KNX_TABLE_RULE), HEISHA_KNX_RULE_COUNT);
  CHECK(!heishaKnxResolve(true, "Rule9", &id));
  CHECK(!heishaKnxResolve(false, "DHWOneShot", &id));      // not a value
  CHECK_EQ(heishaKnxRuleIndex("DHWOneShot", 10), 0);
  CHECK_EQ(heishaKnxRuleIndex("Rule2xx", 5), 2);           // name with a length, as the rules parser passes it
  CHECK_EQ(heishaKnxRuleIndex("DHWOneShot", 9), -1);
  CHECK_EQ(heishaKnxRuleIndex("dhwoneshot", 10), -1);

  // every value and every command has a unique name, resolves back to itself
  // and gets a default datapoint type the stack can transport
  std::map<std::string, int> names;
  unsigned int commandCount = 0;
  for (uint8_t table = HEISHA_KNX_TABLE_TOP; table <= HEISHA_KNX_TABLE_RULE; table++) {
    bool rx = (table >= HEISHA_KNX_TABLE_CMD);
    CHECK(heishaKnxTableSize(table) > 0);
    for (unsigned int i = 0; i < heishaKnxTableSize(table); i++) {
      char name[64], hint[16];
      uint16_t entry = HEISHA_KNX_ID(table, i), back = 0xFFFF;
      CHECK(heishaKnxName(entry, name, sizeof(name)));
      names[name]++;
      heishaKnxDptHint(entry, hint, sizeof(hint));
      bool hintOk = heishaKnxParseDpt(hint, &main, &sub) && heishaKnxDptSupported(main, sub);
      if (!hintOk) {
        printf("  bad datapoint hint %s for %s\n", hint, name);
      }
      CHECK(hintOk);
      if (rx && !heishaKnxCommandUsable(entry)) {
        continue;
      }
      commandCount += rx ? 1 : 0;
      bool resolved = heishaKnxResolve(rx, name, &back);
      if (!resolved || back != entry) {
        printf("  %s does not resolve to itself\n", name);
      }
      CHECK(resolved && back == entry);
    }
  }
  for (const auto &entry : names) {
    if (entry.second != 1) {
      printf("  name %s is used %d times\n", entry.first.c_str(), entry.second);
    }
    CHECK_EQ(entry.second, 1);
  }
  CHECK(commandCount > 60); // all Set... commands are available, not a hand-picked few
  CHECK(!heishaKnxName(HEISHA_KNX_ID(HEISHA_KNX_TABLE_TOP, 250), buf, sizeof(buf)));
  char hint[16];
  heishaKnxResolve(false, "Main_Outlet_Temp", &id);
  heishaKnxDptHint(id, hint, sizeof(hint));
  CHECK_EQ(std::string(hint), "9.001");
  heishaKnxResolve(false, "Heatpump_State", &id);
  heishaKnxDptHint(id, hint, sizeof(hint));
  CHECK_EQ(std::string(hint), "1.001");
  heishaKnxResolve(true, "SetDHWTemp", &id);
  heishaKnxDptHint(id, hint, sizeof(hint));
  CHECK_EQ(std::string(hint), "9.001");
  heishaKnxResolve(true, "SetForceDHW", &id);
  heishaKnxDptHint(id, hint, sizeof(hint));
  CHECK_EQ(std::string(hint), "1.001");
  heishaKnxResolve(true, "SetOperationMode", &id);
  heishaKnxDptHint(id, hint, sizeof(hint));
  CHECK_EQ(std::string(hint), "5.010");

  printf("configuration file\n");
  HeishaKnxConfig cfg = parse(
    "# HeishaMon KNX\r\n"
    "enabled=1\r\n"
    "pa=1.2.30\n"
    "\n"
    "tx=Main_Outlet_Temp,9.001,1/2/3\n"
    "tx = TOP0 , 1.001 , 1/2/4\n"
    "rx=SetDHWTemp,9.001,1/3/1\n");
  CHECK_EQ(cfg.pa, (uint16_t)0x121E); // the line "enabled=" is accepted and ignored
  CHECK_EQ((int)cfg.txCount, 2);
  CHECK_EQ((int)cfg.rxCount, 1);
  CHECK_EQ(cfg.tx[0].id, (uint16_t)HEISHA_KNX_ID(HEISHA_KNX_TABLE_TOP, 6));
  CHECK_EQ(cfg.tx[0].ga, (uint16_t)0x0A03);
  CHECK_EQ((int)cfg.tx[0].dptMain, 9);
  CHECK_EQ(cfg.tx[1].id, (uint16_t)HEISHA_KNX_ID(HEISHA_KNX_TABLE_TOP, 0));
  CHECK_EQ(cfg.rx[0].ga, (uint16_t)0x0B01);

  HeishaKnxConfig defaults = parse("");
  CHECK_EQ(defaults.pa, (uint16_t)HEISHA_KNX_DEFAULT_PA);

  CHECK_EQ(parseError("enabled=1\ntx=Nope,9.001,1/2/3\n"), "line 2: unknown value 'Nope'");
  CHECK_EQ(parseError("rx=Nope,9.001,1/2/3\n"), "line 1: unknown command 'Nope'");
  CHECK_EQ(parseError("tx=Main_Outlet_Temp,9.000,1/2/3\n"), "line 1: unsupported datapoint type '9.000'");
  CHECK_EQ(parseError("tx=Main_Outlet_Temp,9.001,1/2/300\n"), "line 1: invalid group address '1/2/300'");
  CHECK_EQ(parseError("tx=Main_Outlet_Temp,9.001,1/2/3,x\n"), "line 1: invalid group address '1/2/3'");
  // missing and empty fields are named, and the message never quotes another field
  CHECK_EQ(parseError("tx=Main_Outlet_Temp,9.001\n"), "line 1: no group address");
  CHECK_EQ(parseError("tx=Main_Outlet_Temp,9.001,\n"), "line 1: no group address");
  CHECK_EQ(parseError("tx=,9.001,1/2/3\n"), "line 1: no value selected");
  CHECK_EQ(parseError("rx=,1.001,1/2/3\n"), "line 1: no command selected");
  CHECK_EQ(parseError("tx=Main_Outlet_Temp,,1/2/3\n"), "line 1: no datapoint type");
  CHECK_EQ(parseError("tx=Main_Outlet_Temp\n"), "line 1: no datapoint type");
  CHECK_EQ(parseError("tx=A_name_that_is_much_longer_than_any_value_HeishaMon_knows,9.001,1/2/3\n"),
           "line 1: unknown value 'A_name_that_is_much_longer_than_any_value_Heish'");
  CHECK_EQ(parseError("rx=SetCurves,1.001,1/2/3\n"), "line 1: unknown command 'SetCurves'");
  CHECK_EQ(parseError("rx=Main_Outlet_Temp,9.001,1/2/3\n"), "line 1: unknown command 'Main_Outlet_Temp'");
  CHECK_EQ(parseError("tx=SetDHWTemp,9.001,1/2/3\n"), "line 1: unknown value 'SetDHWTemp'");
  CHECK_EQ(parseError("tx=Main_Outlet_Temp,9.001,1/2/3\nrx=SetDHWTemp,9.001,1/2/3\n"), "line 2: group address is used more than once '1/2/3'");
  CHECK_EQ(parseError("pa=1.2\n"), "line 1: invalid individual address (use area.line.device, for example 1.1.250)");
  CHECK_EQ(parseError("foo=1\n"), "line 1: unknown setting");
  CHECK_EQ(parseError("hello\n"), "line 1: expected key=value");

  std::string many;
  for (int i = 0; i < HEISHA_KNX_MAX_TX; i++) {
    many += "tx=TOP" + std::to_string(i) + ",5.010,2/0/" + std::to_string(i + 1) + "\n";
  }
  CHECK_EQ(parseError(many.c_str()), "");
  many += "tx=TOP100,5.010,2/1/1\n";
  CHECK_EQ(parseError(many.c_str()), "line " + std::to_string(HEISHA_KNX_MAX_TX + 1) + ": too many values to send");
}

// ---- suite: device -------------------------------------------------------------

static const char *deviceConfig =
  "enabled=1\n"
  "pa=1.1.50\n"
  "tx=Main_Outlet_Temp,9.001,1/0/1\n"
  "tx=Heatpump_State,1.001,1/0/2\n"
  "tx=Operating_Mode_State,5.010,1/0/3\n"
  "tx=Heat_Power_Production,14.056,1/0/4\n"
  "tx=Operations_Hours,12.001,1/0/5\n"
  "tx=Error,16.000,1/0/6\n"
  "tx=Pump_Duty,5.001,1/0/7\n"
  "tx=Outside_Temp,6.010,1/0/8\n"
  "tx=Compressor_Freq,7.001,1/0/9\n"
  "tx=Z1_Heat_Request_Temp,8.001,1/0/10\n"
  "tx=Operations_Counter,13.001,1/0/11\n"
  "tx=DHW_Temp,9.001,1/0/12\n"
  "rx=SetHeatpump,1.001,1/1/1\n"
  "rx=SetDHWTemp,9.001,1/1/2\n"
  "rx=SetOperationMode,5.010,1/1/3\n"
  "rx=SetForceDHW,1.001,1/1/4\n"
  "rx=SetZ1HeatRequestTemperature,6.010,1/1/5\n"
  "rx=SetQuietMode,5.010,1/1/6\n"
  "rx=SetDemandControl,5.001,1/1/7\n"
  "rx=SetPoolTemp,14.068,1/1/8\n"
  "rx=DHWOneShot,1.001,1/1/9\n"
  "rx=Rule1,12.001,1/1/10\n";

// The one telegram the device sent, or an invalid telegram.
static KnxTelegram only(std::vector<KnxTelegram> telegrams) {
  CHECK_EQ(telegrams.size(), (size_t)1);
  return telegrams.size() == 1 ? telegrams[0] : KnxTelegram();
}

static void suiteDevice() {
  SimDevice dev;
  HeishaKnxConfig cfg = parse(deviceConfig);
  auto &commands = SimDevice::commands();

  printf("start\n");
  CHECK(!dev.knx.running());
  CHECK(dev.knx.begin(cfg));
  CHECK(dev.knx.running());
  CHECK_EQ(std::string(dev.knx.lastError()), "");
  CHECK_EQ(dev.knx.individualAddress(), (uint16_t)0x1132);
  CHECK_EQ((int)dev.knx.txCount(), 12);
  CHECK_EQ((int)dev.knx.rxCount(), 10);
  CHECK(!dev.knx.begin(cfg)); // only once

  printf("no network: nothing is sent, values are kept\n");
  CHECK(!dev.platform.joined);
  CHECK(dev.publish("Main_Outlet_Temp", "35.5"));
  dev.run(500);
  CHECK_EQ(dev.sent().size(), (size_t)0);

  printf("network up: joins the KNX multicast group and sends what it has\n");
  dev.knx.network(true);
  CHECK(dev.platform.joined);
  CHECK_EQ(dev.platform.multicastAddress, (uint32_t)0xE000170C); // 224.0.23.12
  CHECK_EQ((int)dev.platform.multicastPort, 3671);
  dev.run(200);
  KnxTelegram t = only(dev.sent());
  CHECK(t.valid);
  CHECK_EQ(t.source, (uint16_t)0x1132);
  CHECK_EQ(t.destination, GA("1/0/1"));
  CHECK_EQ((int)t.service, (int)KnxTelegram::Write);
  CHECK_EQ(t.data, knxpeer::dpt9(35.5));
  CHECK(std::fabs(knxpeer::dpt9Value(t.data) - 35.5) < 0.01);

  printf("send on change only\n");
  dev.publish("Main_Outlet_Temp", "35.5");
  dev.publish("Main_Outlet_Temp", "35.50");
  dev.run(200);
  CHECK_EQ(dev.sent().size(), (size_t)0);
  dev.publish("Main_Outlet_Temp", "36");
  dev.run(200);
  t = only(dev.sent());
  CHECK_EQ(t.data, knxpeer::dpt9(36.0));
  dev.publish("Main_Outlet_Temp", "-3.5");
  dev.run(200);
  t = only(dev.sent());
  CHECK_EQ(t.data, knxpeer::dpt9(-3.5));
  CHECK(std::fabs(knxpeer::dpt9Value(t.data) + 3.5) < 0.01);

  printf("datapoint encodings on the wire\n");
  struct Case { const char *name; const char *value; const char *ga; Bytes data; bool shortData; };
  const std::vector<Case> cases = {
    { "Heatpump_State", "1", "1/0/2", { 0x01 }, true },                              // 1.001
    { "Heatpump_State", "0", "1/0/2", { 0x00 }, true },
    { "Operating_Mode_State", "4", "1/0/3", { 0x04 }, false },                        // 5.010
    { "Heat_Power_Production", "2400", "1/0/4", knxpeer::dpt14(2400.0f), false },     // 14.056
    { "Operations_Hours", "70000", "1/0/5", { 0x00, 0x01, 0x11, 0x70 }, false },      // 12.001
    { "Error", "H62", "1/0/6", { 'H', '6', '2', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, false }, // 16.000
    { "Pump_Duty", "50", "1/0/7", { 0x80 }, false },                                  // 5.001: 50 % of 255
    { "Outside_Temp", "-5", "1/0/8", { 0xFB }, false },                               // 6.010
    { "Compressor_Freq", "300", "1/0/9", { 0x01, 0x2C }, false },                     // 7.001
    { "Z1_Heat_Request_Temp", "-2", "1/0/10", { 0xFF, 0xFE }, false },                // 8.001
    { "Operations_Counter", "-70000", "1/0/11", { 0xFF, 0xFE, 0xEE, 0x90 }, false },  // 13.001
  };
  for (const Case &c : cases) {
    CHECK(dev.publish(c.name, c.value));
    dev.run(200);
    t = only(dev.sent());
    if (t.destination != GA(c.ga) || t.data != c.data) {
      printf("  %s = %s\n", c.name, c.value);
    }
    CHECK(t.valid);
    CHECK_EQ(t.destination, GA(c.ga));
    CHECK_EQ((int)t.service, (int)KnxTelegram::Write);
    CHECK_EQ(t.data, c.data);
    CHECK_EQ(t.shortData, c.shortData);
  }

  printf("values that do not fit the datapoint type are not sent\n");
  uint32_t errors = dev.knx.conversionErrors();
  dev.publish("Operating_Mode_State", "unknown"); // not a number
  dev.publish("Operating_Mode_State", "-1");      // 5.010 is unsigned
  dev.publish("Operating_Mode_State", "300");     // more than one byte
  dev.run(200);
  CHECK_EQ(dev.sent().size(), (size_t)0);
  CHECK_EQ(dev.knx.conversionErrors(), errors + 3);

  printf("values that are not linked to a group address are ignored\n");
  CHECK(dev.publish("Main_Inlet_Temp", "30"));
  dev.run(200);
  CHECK_EQ(dev.sent().size(), (size_t)0);

  printf("read requests\n");
  dev.peerRead(GA("1/0/1"));
  dev.run(50);
  t = only(dev.sent());
  CHECK_EQ(t.destination, GA("1/0/1"));
  CHECK_EQ((int)t.service, (int)KnxTelegram::Response);
  CHECK_EQ(t.data, knxpeer::dpt9(-3.5));
  dev.peerRead(GA("1/0/2")); // 1 bit value
  dev.run(50);
  t = only(dev.sent());
  CHECK_EQ((int)t.service, (int)KnxTelegram::Response);
  CHECK_EQ(t.data, Bytes({ 0x00 }));
  CHECK(t.shortData);
  dev.peerRead(GA("1/0/12")); // DHW_Temp: no value from the heat pump yet
  dev.peerRead(GA("1/1/2"));  // a command address has nothing to read
  dev.peerRead(GA("5/5/5"));  // not ours
  dev.run(50);
  CHECK_EQ(dev.sent().size(), (size_t)0);

  printf("commands from the bus\n");
  commands.clear();
  dev.peerWrite(GA("1/1/1"), { 0x01 }, true);
  dev.run(20);
  CHECK_EQ(commands.size(), (size_t)1);
  CHECK_EQ(commands.back().first, "SetHeatpump");
  CHECK_EQ(commands.back().second, "1");
  dev.peerWrite(GA("1/1/1"), { 0x00 }, true);
  dev.run(20);
  CHECK_EQ(commands.back().second, "0");
  dev.peerWrite(GA("1/1/1"), { 0x00 }, true); // the same value again is a command again
  dev.run(20);
  CHECK_EQ(commands.size(), (size_t)3);

  dev.peerWrite(GA("1/1/2"), knxpeer::dpt9(48.0)); // hot water target temperature
  dev.run(20);
  CHECK_EQ(commands.back().first, "SetDHWTemp");
  CHECK_EQ(commands.back().second, "48");
  dev.peerWrite(GA("1/1/2"), knxpeer::dpt9(48.5));
  dev.run(20);
  CHECK_EQ(commands.back().second, "48.5");

  dev.peerWrite(GA("1/1/3"), { 0x04 }); // operation mode: heat + DHW
  dev.run(20);
  CHECK_EQ(commands.back().first, "SetOperationMode");
  CHECK_EQ(commands.back().second, "4");

  dev.peerWrite(GA("1/1/4"), { 0x01 }, true); // one-time hot water charge
  dev.run(20);
  CHECK_EQ(commands.back().first, "SetForceDHW");
  CHECK_EQ(commands.back().second, "1");

  dev.peerWrite(GA("1/1/5"), { 0xFD }); // -3: heating curve shift
  dev.run(20);
  CHECK_EQ(commands.back().first, "SetZ1HeatRequestTemperature");
  CHECK_EQ(commands.back().second, "-3");

  dev.peerWrite(GA("1/1/7"), { 0xFF }); // 100 %
  dev.run(20);
  CHECK_EQ(commands.back().first, "SetDemandControl");
  CHECK_EQ(commands.back().second, "100");

  dev.peerWrite(GA("1/1/8"), knxpeer::dpt14(27.5f));
  dev.run(20);
  CHECK_EQ(commands.back().first, "SetPoolTemp");
  CHECK_EQ(commands.back().second, "27.5");
  CHECK_EQ(commands.size(), (size_t)10);
  CHECK_EQ(dev.knx.telegramsReceived(), (uint32_t)10);

  // a 4 byte float arrives with its own precision, not rounded to one decimal
  dev.peerWrite(GA("1/1/8"), knxpeer::dpt14(21.25f));
  dev.run(20);
  CHECK_EQ(commands.back().second, "21.25");
  dev.peerWrite(GA("1/1/8"), knxpeer::dpt14(0.04f));
  dev.run(20);
  CHECK_EQ(commands.back().second, "0.04");
  dev.peerWrite(GA("1/1/8"), knxpeer::dpt14(0.96f));
  dev.run(20);
  CHECK_EQ(commands.back().second, "0.96");
  dev.peerWrite(GA("1/1/8"), knxpeer::dpt14(-30.0f));
  dev.run(20);
  CHECK_EQ(commands.back().second, "-30");
  // a 4 byte unsigned value above the range of a 32 bit long
  dev.peerWrite(GA("1/1/10"), { 0xB2, 0xD0, 0x5E, 0x00 });
  dev.run(20);
  CHECK_EQ(commands.back().first, "Rule1");
  CHECK_EQ(commands.back().second, "3000000000");
  dev.peerWrite(GA("1/1/10"), { 0xFF, 0xFF, 0xFF, 0xFF });
  dev.run(20);
  CHECK_EQ(commands.back().second, "4294967295");

  printf("telegrams that must not trigger anything\n");
  commands.clear();
  dev.peerWrite(GA("1/0/1"), knxpeer::dpt9(99.0));     // a value address is not writable
  dev.peerWrite(GA("5/5/5"), { 0x01 }, true);          // not ours
  dev.peerWrite(GA("1/1/2"), { 0x01 }, true);          // wrong size for 9.001
  dev.peerWrite(GA("1/1/3"), { 0x00, 0x04 });          // wrong size for 5.010
  dev.peerWrite(GA("1/1/2"), { 0x7F, 0xFF });          // the "invalid" value of 9.001
  dev.platform.toDevice.push_back({ 0x06, 0x10, 0x05 });  // truncated frame
  dev.platform.toDevice.push_back(Bytes(40, 0xFF));       // garbage
  dev.platform.toDevice.push_back(knxpeer::routingIndication(SimDevice::PEER_ADDRESS, GA("1/1/1"), KnxTelegram::Response, { 0x01 }, true)); // an answer to someone's read
  dev.run(100);
  CHECK_EQ(commands.size(), (size_t)0);
  CHECK_EQ(dev.sent().size(), (size_t)0);
  dev.peerRead(GA("1/0/1"));
  dev.run(50);
  t = only(dev.sent());
  CHECK_EQ(t.data, knxpeer::dpt9(-3.5)); // value untouched by the write attempt

  printf("commands keep working and the device still sends\n");
  dev.peerWrite(GA("1/1/6"), { 0x02 });
  dev.run(20);
  CHECK_EQ(commands.size(), (size_t)1);
  CHECK_EQ(commands.back().first, "SetQuietMode");
  CHECK_EQ(commands.back().second, "2");
  dev.peerWrite(GA("1/1/9"), { 0x01 }, true); // a rule trigger arrives like a command; the firmware starts the rule
  dev.run(20);
  CHECK_EQ(commands.size(), (size_t)2);
  CHECK_EQ(commands.back().first, "DHWOneShot");
  CHECK_EQ(commands.back().second, "1");
  dev.publish("DHW_Temp", "47");
  dev.run(200);
  t = only(dev.sent());
  CHECK_EQ(t.destination, GA("1/0/12"));
  dev.peerRead(GA("1/0/12")); // now it has a value
  dev.run(50);
  t = only(dev.sent());
  CHECK_EQ((int)t.service, (int)KnxTelegram::Response);
  CHECK_EQ(t.data, knxpeer::dpt9(47.0));

  printf("network loss\n");
  dev.knx.network(false);
  CHECK(!dev.platform.joined);
  dev.publish("DHW_Temp", "48");
  dev.publish("DHW_Temp", "49");
  dev.run(300);
  CHECK_EQ(dev.sent().size(), (size_t)0);
  dev.knx.network(true);
  CHECK(dev.platform.joined);
  dev.run(600);
  // every value the device knows is announced again, once, with its latest value
  // (a telegram sent while the connection broke down is lost without a trace)
  std::vector<KnxTelegram> again = dev.sent();
  CHECK(again.size() > 1);
  int dhw = 0;
  for (size_t i = 0; i < again.size(); i++) {
    for (size_t j = i + 1; j < again.size(); j++) {
      CHECK(again[i].destination != again[j].destination);
    }
    if (again[i].data == knxpeer::dpt9(49.0)) {
      dhw++;
    }
    CHECK(again[i].data != knxpeer::dpt9(48.0));
  }
  CHECK_EQ(dhw, 1);
  dev.run(300);
  CHECK_EQ(dev.sent().size(), (size_t)0);
}

// ---- suite: encode -------------------------------------------------------------

// The limits of every supported datapoint type, values to the bus.
static void suiteEncode() {
  static const char *dpts[] = { "1.001", "5.001", "5.003", "5.010", "5.006", "6.010", "6.020", "7.001", "8.001", "8.010",
                                "8.005", "9.001", "9.002", "9.029", "9.004", "12.001", "13.001", "14.000", "16.000",
                                "17.001", "18.001", "20.102", "20.001" };
  const int count = (int)(sizeof(dpts) / sizeof(dpts[0]));
  std::string text = "pa=1.1.50\n";
  for (int i = 0; i < count; i++) {
    text += "tx=TOP" + std::to_string(i) + "," + dpts[i] + ",2/0/" + std::to_string(i + 1) + "\n";
  }
  HeishaKnxConfig cfg = parse(text.c_str());
  SimDevice dev;
  CHECK(dev.knx.begin(cfg));
  dev.knx.network(true);
  std::map<int, Bytes> onBus;

  // expected: the telegram's data, or {} if the value must not be sent
  auto send = [&](const char *dpt, const char *value, const Bytes &expected) {
    int i = 0;
    while (i < count && strcmp(dpts[i], dpt) != 0) {
      i++;
    }
    uint32_t errors = dev.knx.conversionErrors();
    CHECK(dev.publish(("TOP" + std::to_string(i)).c_str(), value));
    dev.run(50);
    std::vector<KnxTelegram> sent = dev.sent();
    bool ok;
    std::string got = sent.empty() ? "nothing" : knxpeer::hex(sent[0].data);
    if (expected.empty()) {
      ok = sent.empty() && dev.knx.conversionErrors() == errors + 1;
    } else if (expected == onBus[i]) {
      ok = sent.empty() && dev.knx.conversionErrors() == errors; // unchanged on the bus
    } else {
      ok = sent.size() == 1 && sent[0].destination == GA(("2/0/" + std::to_string(i + 1)).c_str()) && sent[0].data == expected;
      onBus[i] = expected;
    }
    CHECK(ok);
    if (!ok) {
      printf("    %s \"%s\": got %s, expected %s\n", dpt, value, got.c_str(), expected.empty() ? "nothing" : knxpeer::hex(expected).c_str());
    }
  };

  printf("1 bit\n");
  send("1.001", "1", { 0x01 });
  send("1.001", "0", { 0x00 });
  send("1.001", "-1", { 0x01 });
  send("1.001", "0.4", { 0x01 });
  send("1.001", "0", { 0x00 });
  send("1.001", "", {});
  send("1.001", "on", {});
  send("1.001", "nan", { 0x01 });

  printf("1 byte unsigned\n");
  send("5.001", "0", { 0x00 });
  send("5.001", "50", { 0x80 }); // 127.5 rounds up
  send("5.001", "100", { 0xFF });
  send("5.001", "49.9", { 0x7F });
  send("5.001", "0.2", { 0x01 });
  send("5.001", "99.9", { 0xFF });
  send("5.001", "100.1", {});
  send("5.001", "-1", {});
  send("5.001", "-0.1", { 0x00 });
  send("5.001", "-0.5", { 0x00 }); // (the stack 1.5.0 sent 0xFF, the full scale)
  send("5.001", " 7", { 0x12 });     // strtod() rules: leading space, hex, trailing text
  send("5.001", "0x10", { 0x29 });
  send("5.001", "7x", { 0x12 });
  send("5.001", "", {});
  send("5.001", "x", {});
  send("5.003", "0", { 0x00 });
  send("5.003", "180", { 0x80 });
  send("5.003", "360", { 0xFF });
  send("5.003", "361", {});
  send("5.003", "-0.5", { 0x00 });
  send("5.010", "0", { 0x00 });
  send("5.010", "255", { 0xFF });
  send("5.010", "12.7", { 0x0C }); // whole numbers: the fraction is cut off
  send("5.010", "255.9", { 0xFF });
  send("5.010", "-0.9", { 0x00 });
  send("5.010", "256", {});
  send("5.010", "-1", {});
  send("5.010", "", {});
  send("5.010", "abc", {});
  send("5.010", "nan", {});
  send("5.006", "254", { 0xFE });
  send("5.006", "255", {});
  send("20.102", "255", { 0xFF });
  send("20.102", "256", {});
  send("20.102", "3", { 0x03 });
  send("20.001", "50", { 0x80 }); // the stack scales x.001 like 5.001
  send("20.001", "101", {});
  send("17.001", "63", { 0x3F });
  send("17.001", "64", {});
  send("17.001", "-1", {});
  send("18.001", "1", { 0x80 });
  send("18.001", "64", { 0x80 });
  send("18.001", "0", { 0x00 });

  printf("1 byte signed\n");
  send("6.010", "-128", { 0x80 });
  send("6.010", "127", { 0x7F });
  send("6.010", "-5", { 0xFB });
  send("6.010", "-128.9", { 0x80 });
  send("6.010", "128", {});
  send("6.010", "-129", {});
  send("6.010", "", {});
  send("6.020", "1", { 0x80 });
  send("6.020", "0", { 0x00 });
  send("6.020", "5", { 0x80 });

  printf("2 byte integers\n");
  send("7.001", "0", { 0x00, 0x00 });
  send("7.001", "65535", { 0xFF, 0xFF });
  send("7.001", "65536", {});
  send("7.001", "-1", {});
  send("7.001", "x", {});
  send("8.001", "-32768", { 0x80, 0x00 });
  send("8.001", "32767", { 0x7F, 0xFF });
  send("8.001", "-2", { 0xFF, 0xFE });
  send("8.001", "32768", {});
  send("8.001", "-32769", {});
  send("8.010", "327.67", { 0x7F, 0xFF });
  send("8.010", "-327.68", { 0x80, 0x00 });
  send("8.010", "0.5", { 0x00, 0x32 });
  send("8.010", "1.15", { 0x00, 0x72 }); // the stack cuts off: 1.15 * 100 is 114.999...
  send("8.010", "-1.15", { 0xFF, 0x8E });
  send("8.010", "327.68", {});
  send("8.010", "-327.69", {});
  send("8.010", "nan", {});
  send("8.005", "5", { 0x00, 0x05 }); // the stack (1.5.0) shifted 8.002-8.007 by the time zone
  send("8.005", "-5", { 0xFF, 0xFB });

  printf("2 byte float\n");
  send("9.001", "0", { 0x00, 0x00 });
  send("9.001", "0.01", { 0x00, 0x01 });
  send("9.001", "0.005", { 0x00, 0x01 }); // half a step rounds away from zero
  send("9.001", "-0.01", { 0x87, 0xFF });
  send("9.001", "-0.005", { 0x87, 0xFF });
  send("9.001", "20.47", { 0x07, 0xFF });  // largest mantissa with exponent 0
  send("9.001", "20.48", { 0x0C, 0x00 });  // exponent 1
  send("9.001", "20.49", { 0x0C, 0x01 });  // 1024.5 rounds up
  send("9.001", "-20.47", { 0x80, 0x01 });
  send("9.001", "-20.48", { 0x8C, 0x00 });
  send("9.001", "-20.49", { 0x8B, 0xFF });
  send("9.001", "40.94", { 0x0F, 0xFF });
  send("9.001", "40.95", { 0x14, 0x00 });  // 2047.5 rounds up to the next exponent
  send("9.001", "81.92", { 0x1C, 0x00 });
  send("9.001", "48.5", knxpeer::dpt9(48.5));
  send("9.001", "-273", { 0xA1, 0x56 }); // -1706 * 0.16 (the peer's dpt9() rounds twice: -1707)
  send("9.001", "-273.01", {});
  send("9.001", "670433.28", { 0x7F, 0xFE }); // the largest value
  send("9.001", "670433.29", {});
  send("9.001", "", {});
  send("9.001", "x", {});
  send("9.001", "nan", {});
  send("9.001", "inf", {});
  send("9.001", "-inf", {});
  send("9.002", "-670760", { 0xF8, 0x01 });
  send("9.002", "-670760.01", {});
  send("9.029", "-670000", { 0xF8, 0x03 });
  send("9.029", "-670760", { 0xF8, 0x01 });
  send("9.029", "-670760.01", {}); // (the stack 1.5.0 went on to -671088.64 and sent that as -10.24)
  send("9.029", "-671088.64", {});
  send("9.029", "-671088.65", {});
  send("9.004", "-0.01", {});
  send("9.004", "0", { 0x00, 0x00 });

  printf("4 byte integers\n");
  send("12.001", "0", { 0x00, 0x00, 0x00, 0x00 });
  send("12.001", "4294967295", { 0xFF, 0xFF, 0xFF, 0xFF });
  send("12.001", "4294967296", {});
  send("12.001", "-1", {});
  send("12.001", "-0.5", { 0x00, 0x00, 0x00, 0x00 });
  send("12.001", "", {});
  send("12.001", "nan", {});
  send("13.001", "-2147483648", { 0x80, 0x00, 0x00, 0x00 });
  send("13.001", "2147483647", { 0x7F, 0xFF, 0xFF, 0xFF });
  send("13.001", "2147483648", {});
  send("13.001", "-2147483649", {});
  send("13.001", "-1", { 0xFF, 0xFF, 0xFF, 0xFF });
  send("13.001", "nan", {});

  printf("4 byte float\n");
  send("14.000", "0.000001", knxpeer::dpt14(0.000001f));
  send("14.000", "1e30", knxpeer::dpt14(1e30f));
  send("14.000", "-2.5e-20", knxpeer::dpt14(-2.5e-20f));
  send("14.000", "21.25", knxpeer::dpt14(21.25f));
  send("14.000", "", {});
  send("14.000", "x", {});
  send("14.000", "inf", {});
  send("14.000", "1e84", {});
  send("14.000", "-1e84", {});
  send("14.000", "1e39", { 0x7F, 0x80, 0x00, 0x00 }); // beyond a float but within the stack's limit: infinite
  send("14.000", "nan", { 0x7F, 0xC0, 0x00, 0x00 });

  printf("text\n");
  send("16.000", "", Bytes(14, 0));
  send("16.000", "nan", { 'n', 'a', 'n', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 });
  send("16.000", "ABCDEFGHIJKLMN", { 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', 'N' });
  send("16.000", "ABCDEFGHIJKLMNOP", { 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', 'N' });
  send("16.000", "abcdefghijklmnop", { 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm', 'n' });
  send("16.000", "1 \xC3\xA4", { '1', ' ', '?', '?', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }); // 7 bit ASCII
}

// ---- suite: decode -------------------------------------------------------------

// The limits of every supported datapoint type, commands from the bus.
static void suiteDecode() {
  static const char *dpts[] = { "1.001", "5.001", "5.003", "5.006", "6.010", "6.020", "7.001", "8.001",
                                "8.010", "9.001", "12.001", "13.001", "14.000", "16.000", "17.001", "18.001" };
  static const char *names[] = { "SetHeatpump", "SetDHWTemp", "SetOperationMode", "SetForceDHW", "SetZ1HeatRequestTemperature",
                                 "SetQuietMode", "SetDemandControl", "SetPoolTemp", "DHWOneShot", "Rule1", "Rule2", "Rule3",
                                 "Rule4", "Rule5", "Rule6", "Rule7" };
  const int count = (int)(sizeof(dpts) / sizeof(dpts[0]));
  static_assert(sizeof(dpts) == sizeof(names), "one command per datapoint type");
  std::string text = "pa=1.1.50\n";
  for (int i = 0; i < count; i++) {
    text += std::string("rx=") + names[i] + "," + dpts[i] + ",3/0/" + std::to_string(i + 1) + "\n";
  }
  HeishaKnxConfig cfg = parse(text.c_str());
  SimDevice dev;
  CHECK(dev.knx.begin(cfg));
  dev.knx.network(true);
  auto &commands = SimDevice::commands();

  // expected: the command's value, or nullptr if the telegram must not become a command
  auto receive = [&](const char *dpt, const Bytes &data, const char *expected) {
    int i = 0;
    while (i < count && strcmp(dpts[i], dpt) != 0) {
      i++;
    }
    uint32_t errors = dev.knx.conversionErrors();
    size_t before = commands.size();
    dev.peerWrite(GA(("3/0/" + std::to_string(i + 1)).c_str()), data, dpt[0] == '1' && dpt[1] == '.');
    dev.run(20);
    bool ok;
    std::string got = commands.size() == before ? "nothing" : "\"" + commands.back().second + "\"";
    if (expected == nullptr) {
      ok = commands.size() == before && dev.knx.conversionErrors() == errors + 1;
    } else {
      ok = commands.size() == before + 1 && commands.back().first == names[i] && commands.back().second == expected;
    }
    CHECK(ok);
    if (!ok) {
      printf("    %s %s: got %s, expected %s\n", dpt, knxpeer::hex(data).c_str(), got.c_str(), expected ? expected : "nothing");
    }
  };

  printf("1 bit and 1 byte\n");
  receive("1.001", { 0x01 }, "1");
  receive("1.001", { 0x00 }, "0");
  receive("5.001", { 0x00 }, "0");
  receive("5.001", { 0x01 }, "0");
  receive("5.001", { 0x80 }, "50");
  receive("5.001", { 0x7F }, "50");
  receive("5.001", { 0xFF }, "100");
  receive("5.003", { 0x80 }, "181");
  receive("5.003", { 0xB4 }, "254");
  receive("5.003", { 0xC0 }, "271");
  receive("5.003", { 0xFF }, "360"); // (the stack 1.5.0 handed out angles above 255 modulo 256: 104)
  receive("5.006", { 0xFE }, "254");
  receive("5.006", { 0xFF }, nullptr);
  receive("6.010", { 0x80 }, "-128");
  receive("6.010", { 0x7F }, "127");
  receive("6.010", { 0xFF }, "-1");
  receive("6.020", { 0x80 }, "1");
  receive("6.020", { 0x7F }, "0");
  receive("17.001", { 0xFF }, "63");
  receive("18.001", { 0x80 }, "1");
  receive("18.001", { 0x7F }, "0");

  printf("2 byte\n");
  receive("7.001", { 0xFF, 0xFF }, "65535");
  receive("7.001", { 0x00, 0x00 }, "0");
  receive("8.001", { 0x80, 0x00 }, "-32768");
  receive("8.001", { 0x7F, 0xFF }, "32767");
  receive("8.010", { 0x7F, 0xFF }, "327.7");
  receive("8.010", { 0x80, 0x00 }, "-327.7");
  receive("8.010", { 0x00, 0x72 }, "1.1");
  receive("8.010", { 0xFF, 0x9C }, "-1");
  receive("9.001", { 0x00, 0x01 }, "0");
  receive("9.001", { 0x87, 0xFF }, "0");
  receive("9.001", { 0x80, 0x00 }, "-20.5");
  receive("9.001", { 0x0C, 0x01 }, "20.5");
  receive("9.001", { 0x14, 0x00 }, "41"); // 40.96: one decimal at most, and only if it is not .0
  receive("9.001", { 0x7F, 0xFC }, "669777.9");
  receive("9.001", { 0xF8, 0x01 }, "-670761");
  receive("9.001", { 0x7F, 0xFD }, nullptr); // above 670000
  receive("9.001", { 0x7F, 0xFE }, nullptr);
  receive("9.001", { 0x7F, 0xFF }, nullptr); // "invalid"

  printf("4 byte\n");
  receive("12.001", { 0x00, 0x00, 0x00, 0x00 }, "0");
  receive("13.001", { 0x80, 0x00, 0x00, 0x00 }, "-2147483648");
  receive("13.001", { 0x7F, 0xFF, 0xFF, 0xFF }, "2147483647");
  receive("13.001", { 0xFF, 0xFF, 0xFF, 0xFF }, "-1");
  receive("14.000", knxpeer::dpt14(0.000001f), "1e-06");
  receive("14.000", knxpeer::dpt14(1e30f), "1e+30");
  receive("14.000", knxpeer::dpt14(-123456.7f), "-123457");
  receive("14.000", { 0x7F, 0xC0, 0x00, 0x00 }, nullptr); // not a number
  receive("14.000", { 0x7F, 0x80, 0x00, 0x00 }, nullptr); // infinite
  receive("14.000", { 0xFF, 0x80, 0x00, 0x00 }, nullptr);

  printf("text\n");
  receive("16.000", { 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', 'N' }, "ABCDEFGHIJKLMN");
  receive("16.000", { 'H', '6', '2', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, "H62");
}

// ---- suite: limits -------------------------------------------------------------

static void suiteLimits() {
  // the largest configuration the firmware accepts
  std::string text = "enabled=1\npa=15.15.200\n";
  for (int i = 0; i < HEISHA_KNX_MAX_TX; i++) {
    text += "tx=TOP" + std::to_string(i) + ",14.000,4/" + std::to_string(i / 200) + "/" + std::to_string(i % 200 + 1) + "\n";
  }
  std::string lastCommand;
  for (int i = 0, added = 0; added < HEISHA_KNX_MAX_RX; i++) {
    char name[64];
    if (!heishaKnxCommandUsable(HEISHA_KNX_ID(HEISHA_KNX_TABLE_CMD, i))) {
      continue;
    }
    heishaKnxName(HEISHA_KNX_ID(HEISHA_KNX_TABLE_CMD, i), name, sizeof(name));
    text += std::string("rx=") + name + ",14.000,5/0/" + std::to_string(++added) + "\n";
    lastCommand = name;
  }
  HeishaKnxConfig cfg = parse(text.c_str());
  CHECK_EQ((int)cfg.txCount, HEISHA_KNX_MAX_TX);
  CHECK_EQ((int)cfg.rxCount, HEISHA_KNX_MAX_RX);

  printf("largest configuration fits the table memory (%u bytes for %d + %d group addresses)\n",
         (unsigned)HeishaKnx::tableMemorySize(), HEISHA_KNX_MAX_TX, HEISHA_KNX_MAX_RX);
  SimDevice dev;
  bool started = false;
  try {
    started = dev.knx.begin(cfg);
  } catch (const std::exception &e) {
    printf("  %s\n", e.what());
  }
  CHECK(started);
  dev.knx.network(true);

  printf("a full update of all values is spread out below the bus rate limit\n");
  for (int i = 0; i < HEISHA_KNX_MAX_TX; i++) {
    dev.knx.publish(HEISHA_KNX_ID(HEISHA_KNX_TABLE_TOP, i), std::to_string(i + 0.5).c_str());
  }
  std::vector<uint32_t> times;
  std::map<uint16_t, int> perAddress;
  uint32_t start = millis();
  for (int ms = 0; ms < 10000 && times.size() < (size_t)HEISHA_KNX_MAX_TX; ms++) {
    dev.run(1);
    for (const KnxTelegram &t : dev.sent()) {
      CHECK(t.valid);
      times.push_back(millis() - start);
      perAddress[t.destination]++;
    }
  }
  CHECK_EQ(times.size(), (size_t)HEISHA_KNX_MAX_TX); // nothing lost
  CHECK_EQ(perAddress.size(), (size_t)HEISHA_KNX_MAX_TX); // every value exactly once
  int worstSecond = 0;
  for (size_t i = 0; i < times.size(); i++) {
    int inWindow = 0;
    for (size_t j = i; j < times.size() && times[j] < times[i] + 1000; j++) {
      inWindow++;
    }
    worstSecond = inWindow > worstSecond ? inWindow : worstSecond;
    if (i > 0) {
      CHECK(times[i] - times[i - 1] >= HEISHA_KNX_SEND_INTERVAL);
    }
  }
  printf("  %d telegrams in %u ms, at most %d per second\n", (int)times.size(), times.empty() ? 0 : times.back(), worstSecond);
  CHECK(worstSecond <= 40); // KNXnet/IP routing allows 50
  dev.run(2000);
  CHECK_EQ(dev.sent().size(), (size_t)0); // and no repeats

  printf("the last group address of each kind works\n");
  dev.peerRead(GA(("4/" + std::to_string((HEISHA_KNX_MAX_TX - 1) / 200) + "/" + std::to_string((HEISHA_KNX_MAX_TX - 1) % 200 + 1)).c_str()));
  dev.run(50);
  KnxTelegram t = only(dev.sent());
  CHECK_EQ((int)t.service, (int)KnxTelegram::Response);
  CHECK_EQ(t.data, knxpeer::dpt14((float)(HEISHA_KNX_MAX_TX - 1 + 0.5)));
  dev.peerWrite(GA(("5/0/" + std::to_string(HEISHA_KNX_MAX_RX)).c_str()), knxpeer::dpt14(7.0f));
  dev.run(50);
  CHECK_EQ(SimDevice::commands().size(), (size_t)1);
  if (!SimDevice::commands().empty()) {
    CHECK_EQ(SimDevice::commands().back().first, lastCommand);
    CHECK_EQ(SimDevice::commands().back().second, "7");
  }
}

// ---- suite: empty --------------------------------------------------------------

static void suiteEmpty() {
  printf("enabled without any group address\n");
  SimDevice dev;
  HeishaKnxConfig cfg = parse("enabled=1\n");
  bool started = false;
  try {
    started = dev.knx.begin(cfg);
    dev.knx.network(true);
    dev.publish("Main_Outlet_Temp", "35.5");
    dev.peerWrite(GA("1/1/1"), { 0x01 }, true);
    dev.peerRead(GA("1/0/1"));
    dev.run(500);
  } catch (const std::exception &e) {
    printf("  %s\n", e.what());
    started = false;
  }
  CHECK(started);
  CHECK_EQ(dev.sent().size(), (size_t)0);
  CHECK_EQ(SimDevice::commands().size(), (size_t)0);
  CHECK_EQ(dev.knx.individualAddress(), (uint16_t)HEISHA_KNX_DEFAULT_PA);
}

// ---- json: the name list the KNX web page loads --------------------------------

// Prints the document exactly as the firmware assembles it for /knxdata (without
// the status object); run_tests.py checks that it is valid JSON.
static int printNamesJson() {
  std::string document = "{";
  char part[HEISHA_KNX_JSON_PART_SIZE];
  for (unsigned int i = 0; i < heishaKnxNamesJsonParts(); i++) {
    size_t length = heishaKnxNamesJson(i, part, sizeof(part));
    if (length == 0 || length != strlen(part) || length >= sizeof(part) - 1) {
      fprintf(stderr, "part %u has length %u\n", i, (unsigned)length);
      return 1;
    }
    document += part;
  }
  char beyond[8] = "x";
  if (heishaKnxNamesJson(heishaKnxNamesJsonParts(), beyond, sizeof(beyond)) != 0) {
    fprintf(stderr, "a part after the last one\n");
    return 1;
  }
  document += "}";
  printf("%s\n", document.c_str());
  return 0;
}

int main(int argc, char **argv) {
  if (argc == 2 && strcmp(argv[1], "json") == 0) {
    return printNamesJson();
  }
  const std::map<std::string, std::function<void()>> suites = {
    { "text", suiteText }, { "device", suiteDevice }, { "encode", suiteEncode }, { "decode", suiteDecode },
    { "limits", suiteLimits }, { "empty", suiteEmpty },
  };
  if (argc != 2 || suites.find(argv[1]) == suites.end()) {
    printf("usage: test_knx <suite>\nsuites:");
    for (const auto &suite : suites) {
      printf(" %s", suite.first.c_str());
    }
    printf("\n");
    return 2;
  }
  setvbuf(stdout, nullptr, _IONBF, 0);
  suites.at(argv[1])();
  printf("%s: %s (%d checks, %d failed)\n", failures == 0 ? "PASS" : "FAIL", argv[1], checks, failures);
  return failures == 0 ? 0 : 1;
}
