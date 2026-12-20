#ifndef _HEISHA_KNX_H_
#define _HEISHA_KNX_H_

/*
 * KNX (KNXnet/IP routing) support for HeishaMon, built on the thelsing/knx stack
 * (https://github.com/thelsing/knx).
 *
 * It follows the way Tasmota does KNX: there is no ETS application program. The
 * individual address and the group addresses are configured on the device's own
 * web page, and every group address is linked to one HeishaMon value (sent to the
 * bus) or to one HeishaMon command (received from the bus).
 *
 * The thelsing stack is a full KNX device stack that normally gets its address,
 * association and group object tables downloaded by ETS. HeishaKnx builds those
 * tables from the HeishaMon configuration and loads them into the stack at boot,
 * using the same load state machine ETS drives. The stack itself is unmodified.
 *
 * Compile-time opt-in: everything is inside USE_KNX. Required build flags:
 *   -DUSE_KNX -DMASK_VERSION=0x57B0 -DKNX_NO_AUTOMATIC_GLOBAL_INSTANCE
 *   -DKNX_NO_PRINT -DSMALL_GROUPOBJECT
 * (see scripts/build_*_knx.sh and the knx environments in platformio.ini).
 *
 * This header is free of thelsing and Arduino includes so the host-side
 * simulation (tests/knx) can use it too.
 */

// Rule triggers: a telegram on a group address linked to one of these names
// starts the rule block `on knx#<name> then ... end`; the received value can be
// read there as `knx#<name>`. (Outside USE_KNX so the rules test harness knows them.)
#define HEISHA_KNX_RULE_NAMES "DHWOneShot", "Rule1", "Rule2", "Rule3", "Rule4", "Rule5", "Rule6", "Rule7", "Rule8"
#define HEISHA_KNX_RULE_COUNT 9

#ifdef USE_KNX

#include <stddef.h>
#include <stdint.h>

class Platform;  // thelsing/knx platform abstraction
class Bau57B0;   // thelsing/knx KNX IP device
class GroupObject;

#ifndef HEISHA_KNX_MAX_TX
  #if defined(ESP8266)
    #define HEISHA_KNX_MAX_TX 32 // values sent to the bus
  #else
    #define HEISHA_KNX_MAX_TX 64
  #endif
#endif
#ifndef HEISHA_KNX_MAX_RX
  #if defined(ESP8266)
    #define HEISHA_KNX_MAX_RX 16 // commands received from the bus
  #else
    #define HEISHA_KNX_MAX_RX 32
  #endif
#endif

// KNXnet/IP routing allows 50 telegrams per second; stay well below it.
#ifndef HEISHA_KNX_SEND_INTERVAL
  #define HEISHA_KNX_SEND_INTERVAL 30 // ms between two telegrams
#endif

// A value or command is identified by its table and its index in that table.
#define HEISHA_KNX_TABLE_TOP    0 // decode.h topics[]            (main/values/...)
#define HEISHA_KNX_TABLE_XTOP   1 // decode.h xtopics[]           (extra block, K/L series)
#define HEISHA_KNX_TABLE_OPT    2 // decode.h optTopics[]         (optional PCB)
#define HEISHA_KNX_TABLE_CMD    3 // commands.h commands[]
#define HEISHA_KNX_TABLE_OPTCMD 4 // commands.h optionalCommands[]
#define HEISHA_KNX_TABLE_RULE   5 // HEISHA_KNX_RULE_NAMES: starts a rule instead of a heat pump command
#define HEISHA_KNX_ID(table, index) ((uint16_t)(((table) << 8) | ((index) & 0xFF)))
#define HEISHA_KNX_ID_TABLE(id) ((uint8_t)((id) >> 8))
#define HEISHA_KNX_ID_INDEX(id) ((uint8_t)((id) & 0xFF))

#define HEISHA_KNX_DEFAULT_PA 0x11FA // 1.1.250

struct HeishaKnxEntry {
  uint16_t id;     // HEISHA_KNX_ID(table, index)
  uint16_t ga;     // group address
  uint16_t dptSub; // datapoint type, sub number  (the 001 in 9.001)
  uint8_t dptMain; // datapoint type, main number (the 9 in 9.001)
};

struct HeishaKnxConfig {
  uint16_t pa = HEISHA_KNX_DEFAULT_PA; // individual (physical) address
  uint8_t txCount = 0;
  uint8_t rxCount = 0;
  HeishaKnxEntry tx[HEISHA_KNX_MAX_TX];
  HeishaKnxEntry rx[HEISHA_KNX_MAX_RX];
};

// ---- addresses and datapoint types as text ----------------------------------
bool heishaKnxParseGA(const char *text, uint16_t *ga);                    // "1/2/3" or "1/515"
bool heishaKnxParsePA(const char *text, uint16_t *pa);                    // "1.1.250"
bool heishaKnxParseDpt(const char *text, uint8_t *main, uint16_t *sub);   // "9.001" or "9"
void heishaKnxFormatGA(uint16_t ga, char *buf, size_t len);
void heishaKnxFormatPA(uint16_t pa, char *buf, size_t len);
// True if HeishaKnx can transport this datapoint type.
bool heishaKnxDptSupported(uint8_t main, uint16_t sub);

// ---- configuration file (/knx.txt) ------------------------------------------
// One setting per line:
//   pa=1.1.250
//   tx=<value name>,<dpt>,<group address>      e.g. tx=Main_Outlet_Temp,9.001,1/2/3
//   rx=<command name>,<dpt>,<group address>    e.g. rx=SetDHWTemp,9.001,1/3/1
// Empty lines and lines starting with '#' are ignored, and so is a line "enabled=...":
// whether KNX runs is a setting of the firmware (settingsStruct.knx), not of this file.

// Translates a value name (rx == false) or command name (rx == true) to its id.
typedef bool (*HeishaKnxResolveFn)(bool rx, const char *name, uint16_t *id);

// Adds one line to cfg. On failure returns false with a message in err.
bool heishaKnxParseLine(HeishaKnxConfig &cfg, const char *line, HeishaKnxResolveFn resolve, char *err, size_t errLen);
// Parses a whole file. On failure err holds "line <n>: <message>".
bool heishaKnxParseConfig(const char *text, HeishaKnxConfig &cfg, HeishaKnxResolveFn resolve, char *err, size_t errLen);

// ---- the KNX device ---------------------------------------------------------
class HeishaKnx {
  public:
    typedef void (*CommandFn)(uint16_t id, const char *value);
    typedef void (*LogFn)(const char *message);

    // Size of the stack's table memory the platform must provide through
    // getNonVolatileMemoryStart()/getNonVolatileMemorySize(). It is plain RAM:
    // the tables are rebuilt from the HeishaMon configuration at every boot.
    static size_t tableMemorySize();

    // The platform must outlive this object. There can be only one HeishaKnx.
    HeishaKnx(Platform &platform, CommandFn command, LogFn log);

    // Creates the KNX device and loads the configuration into it. Call once.
    bool begin(const HeishaKnxConfig &cfg);
    // Tell the stack whether the IP network is usable; it (re)joins the KNX
    // multicast group when the network comes up.
    void network(bool up);
    void loop();

    // A HeishaMon value was decoded. Sends it on its group address(es) when it
    // is linked and differs from what the bus already knows.
    void publish(uint16_t id, const char *value);

    bool running() const { return _running; }
    bool networkUp() const { return _netUp; }
    uint16_t individualAddress() const { return _pa; }
    uint8_t txCount() const { return _txCount; }
    uint8_t rxCount() const { return _rxCount; }
    uint32_t telegramsSent() const { return _sent; }
    uint32_t telegramsReceived() const { return _received; }
    uint32_t conversionErrors() const { return _errors; }
    const char *lastError() const { return _error; }

    // called by the stack
    void groupObjectUpdated(GroupObject &go);

  private:
    bool loadTable(int objectType, const uint8_t *data, uint32_t size);
    bool loadControl(int objectType, const uint8_t *event);
    bool encode(const HeishaKnxEntry &entry, const char *value, uint8_t *payload, size_t length);
    bool decode(const HeishaKnxEntry &entry, GroupObject &go, char *value, size_t length);
    void fail(const char *message);

    Platform &_platform;
    Bau57B0 *_bau = nullptr;
    CommandFn _command;
    LogFn _log;
    HeishaKnxEntry _entries[HEISHA_KNX_MAX_TX + HEISHA_KNX_MAX_RX]; // tx first, then rx; entry i is group object i + 1
    uint64_t _pending = 0; // bit i: value i changed and waits for its telegram
    uint8_t _txCount = 0;
    uint8_t _rxCount = 0;
    uint8_t _nextPending = 0;
    uint16_t _pa = HEISHA_KNX_DEFAULT_PA;
    bool _running = false;
    bool _netUp = false;
    uint32_t _lastSend = 0;
    uint32_t _sent = 0;
    uint32_t _received = 0;
    uint32_t _errors = 0;
    char _error[64];
};

// ---- names (HeishaKnxNames.cpp, backed by decode.h / commands.h) --------------
bool heishaKnxResolve(bool rx, const char *name, uint16_t *id);
// Name of a value or command. Returns false if the id does not exist.
bool heishaKnxName(uint16_t id, char *buf, size_t len);
// Number of entries in a HEISHA_KNX_TABLE_* table.
unsigned int heishaKnxTableSize(uint8_t table);
// A datapoint type that fits the value or command, e.g. "9.001".
void heishaKnxDptHint(uint16_t id, char *buf, size_t len);
// False for commands that can not be carried by a KNX datapoint (JSON payloads).
bool heishaKnxCommandUsable(uint16_t id);
// Index of a rule trigger name (not necessarily terminated), -1 if there is none.
int heishaKnxRuleIndex(const char *name, size_t len);
// The selectable names with their default datapoint type as JSON members,
//   "values":[["Heatpump_State","1.001"],...],"commands":[["SetHeatpump","1.001"],...]
// cut into parts small enough for the web server. Writes part number `part`
// (0 .. heishaKnxNamesJsonParts() - 1) to buf and returns its length.
#define HEISHA_KNX_JSON_PART_SIZE 640
unsigned int heishaKnxNamesJsonParts();
size_t heishaKnxNamesJson(unsigned int part, char *buf, size_t len);

// ---- firmware glue (HeishaKnxBridge.cpp, ESP8266/ESP32 only) -------------------
#define HEISHA_KNX_CONFIG_FILE "/knx.txt"

// Call once at boot: starts KNX with /knx.txt when it is switched on in the settings
// (and the last reset was not a crash). Costs no RAM otherwise.
void knxSetup();
// Call from loop(). Also starts KNX when it is switched on later and leaves the bus when
// it is switched off.
void knxLoop();
// Called by the decoders for every value they publish to MQTT.
void knxPublish(uint8_t table, unsigned int index, const char *value);
// For the rules engine: the last value received for the rule trigger `name`
// (the part after "knx#"). False if nothing was received since boot.
bool knxRuleValue(const char *name, float *value);
// POST /knxaddrules: appends the built-in hot water one-shot rules to /rules.txt.
struct webserver_t;
int knxAddRules(struct webserver_t *client);

// Web: GET /knxdata (status and selectable names), GET /knxconfig (the file),
// POST /saveknx (new file in the form field "config").
struct webserver_t;
int handleKnxData(struct webserver_t *client);
int handleKnxConfig(struct webserver_t *client);
void knxSaveBegin(struct webserver_t *client);
void knxSaveData(struct webserver_t *client, const unsigned char *data, unsigned int len);
int knxSaveEnd(struct webserver_t *client);
void knxSaveAbort(struct webserver_t *client);

#endif // USE_KNX
#endif
