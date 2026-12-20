// Connects HeishaKnx to the firmware: network (WiFi/Ethernet multicast), the
// configuration file on LittleFS, the heat pump commands and the web interface.

#if defined(USE_KNX) && (defined(ESP8266) || defined(ESP32))

#include "webfunctions.h" // settingsStruct, WiFi/ETH, LittleFS, log_message
#include "HeishaKnx.h"
#include "HeishaKnxRules.h"
#include "commands.h"
#include "rules.h"
#include "src/common/timerqueue.h"
#include "src/common/webserver.h"

#include <WiFiUdp.h>
#include <new>
#include <knx.h>

#ifndef KNX_NO_PRINT
  // On the ESP8266 the debug output of the stack would go to the heat pump's serial port.
  #error "Build with -DKNX_NO_PRINT"
#endif

extern settingsStruct heishamonSettings;
bool send_command(byte *command, int length);

#define KNX_CONFIG_NEW "/knx.new"
#define KNX_CONFIG_BAD "/knx.bad"
#define KNX_FILE_CHUNK 128
#define KNX_CONFIG_MAX_SIZE 4096 // the largest configuration (48 lines) is below 2.5 kB

// ---- platform: the stack's view of the ESP ---------------------------------------

#ifdef ESP32
// Ethernet is preferred over WiFi when it has a link and an address.
static bool knxOnEthernet() {
  return ETH.connected() && ETH.hasIP();
}
#endif

static IPAddress knxLocalIP() {
#ifdef ESP32
  if (knxOnEthernet()) {
    return ETH.localIP();
  }
#endif
  return WiFi.localIP();
}

static bool knxNetworkUp() {
#ifdef ESP32
  if (knxOnEthernet()) {
    return true;
  }
#endif
  return WiFi.status() == WL_CONNECTED;
}

static IPAddress toIPAddress(uint32_t address) { // stack: first octet in the high byte
  return IPAddress((uint8_t)(address >> 24), (uint8_t)(address >> 16), (uint8_t)(address >> 8), (uint8_t)address);
}

class HeishaKnxPlatform : public Platform {
  public:
    HeishaKnxPlatform() {
      _memorySize = HeishaKnx::tableMemorySize();
      _memory = (uint8_t *)calloc(_memorySize, 1);
    }
    bool ready() const { return _memory != nullptr; }

    // address, mask, gateway and MAC all come from the interface KNX uses
    uint32_t currentIpAddress() override { return (uint32_t)knxLocalIP(); }
    uint32_t currentSubnetMask() override {
#ifdef ESP32
      if (knxOnEthernet()) {
        return (uint32_t)ETH.subnetMask();
      }
#endif
      return (uint32_t)WiFi.subnetMask();
    }
    uint32_t currentDefaultGateway() override {
#ifdef ESP32
      if (knxOnEthernet()) {
        return (uint32_t)ETH.gatewayIP();
      }
#endif
      return (uint32_t)WiFi.gatewayIP();
    }
    void macAddress(uint8_t *data) override {
#ifdef ESP32
      if (knxOnEthernet()) {
        ETH.macAddress(data);
        return;
      }
#endif
      WiFi.macAddress(data);
    }

    uint32_t uniqueSerialNumber() override {
#ifdef ESP8266
      return ESP.getChipId();
#else
      uint64_t mac = ESP.getEfuseMac();
      return (uint32_t)(mac >> 32) ^ (uint32_t)mac;
#endif
    }

    void restart() override { ESP.restart(); }

    // The stack can not continue. Take the configuration out of the way so the
    // device does not end up in a reboot loop, then restart.
    void fatalError() override {
      log_message((char *)"KNX: fatal error in the KNX stack, disabling KNX and restarting");
      LittleFS.remove(KNX_CONFIG_BAD);
      LittleFS.rename(HEISHA_KNX_CONFIG_FILE, KNX_CONFIG_BAD);
      delay(200);
      ESP.restart();
      while (true) {
        delay(100);
      }
    }

    void setupMultiCast(uint32_t addr, uint16_t port) override {
#ifdef HEISHA_KNX_TEST_MULTICAST
      addr = HEISHA_KNX_TEST_MULTICAST; // bench test build: a private group, so nothing reaches a real KNX installation
#endif
      _multicast = toIPAddress(addr);
      _port = port;
#ifdef ESP8266
      _udp.beginMulticast(knxLocalIP(), _multicast, port);
#else
      _udp.beginMulticast(_multicast, port);
#endif
    }

    void closeMultiCast() override { _udp.stop(); }

    bool sendBytesMultiCast(uint8_t *buffer, uint16_t len) override {
#ifdef ESP8266
      if (!_udp.beginPacketMulticast(_multicast, _port, knxLocalIP())) {
        return false;
      }
#else
      if (!_udp.beginMulticastPacket()) {
        return false;
      }
#endif
      _udp.write(buffer, len);
      return _udp.endPacket() == 1;
    }

    int readBytesMultiCast(uint8_t *buffer, uint16_t maxLen, uint32_t &srcAddr, uint16_t &srcPort) override {
      int len = _udp.parsePacket();
      if (len <= 0) {
        return 0;
      }
      if (len > maxLen) {
        return 0; // not a KNX telegram; the next parsePacket() drops it
      }
      len = _udp.read(buffer, len);
      IPAddress remote = _udp.remoteIP();
      srcAddr = ((uint32_t)remote[0] << 24) | ((uint32_t)remote[1] << 16) | ((uint32_t)remote[2] << 8) | remote[3];
      srcPort = _udp.remotePort();
      return len > 0 ? len : 0;
    }

    bool sendBytesUniCast(uint32_t addr, uint16_t port, uint8_t *buffer, uint16_t len) override {
      if (_udp.beginPacket(toIPAddress(addr), port) != 1) {
        return false;
      }
      _udp.write(buffer, len);
      return _udp.endPacket() == 1;
    }

    // The stack's tables live in RAM: they are rebuilt from /knx.txt at every boot,
    // so nothing has to be written to flash.
    uint8_t *getEepromBuffer(uint32_t size) override { return _memory; }
    void commitToEeprom() override {}
    size_t getNonVolatileMemorySize() override { return _memorySize; }

  private:
    WiFiUDP _udp;
    IPAddress _multicast;
    uint16_t _port = 0;
    uint8_t *_memory = nullptr;
    size_t _memorySize = 0;
};

// ---- device ------------------------------------------------------------------------

static HeishaKnx *knx = nullptr;
static bool knxStartTried = false; // one attempt per switching on, see knxLoop()
static char knxStartError[64] = "";
static uint32_t knxAddress = 0; // IP address the multicast group was joined with

static void knxLog(const char *message) {
  log_message((char *)message);
}

// Last value received for each rule trigger (knx#<name> in the rules).
static float knxRuleValues[HEISHA_KNX_RULE_COUNT];
static uint16_t knxRuleReceived = 0; // bit per rule trigger

bool knxRuleValue(const char *name, float *value) {
  int index = heishaKnxRuleIndex(name, strlen(name));
  if (index < 0 || (knxRuleReceived & (1U << index)) == 0) {
    return false;
  }
  *value = knxRuleValues[index];
  return true;
}

// A telegram arrived on a group address that is linked to a command. The stack calls this
// from deep inside its receive path (a 512 byte frame buffer and several layers are on the
// stack), and a command can run a rule and send to the heat pump: it is only noted here and
// carried out by knxLoop().
#define KNX_COMMAND_QUEUE 4
static struct {
  uint16_t id;
  char value[16];
} knxCommands[KNX_COMMAND_QUEUE];
static uint8_t knxCommandFirst = 0;
static uint8_t knxCommandCount = 0;

static void knxCommand(uint16_t id, const char *value) {
  if (knxCommandCount >= KNX_COMMAND_QUEUE) {
    log_message((char *)"KNX: too many commands at once, one was dropped");
    return;
  }
  uint8_t slot = (uint8_t)((knxCommandFirst + knxCommandCount) % KNX_COMMAND_QUEUE);
  knxCommands[slot].id = id;
  strncpy(knxCommands[slot].value, value, sizeof(knxCommands[slot].value) - 1);
  knxCommands[slot].value[sizeof(knxCommands[slot].value) - 1] = '\0';
  knxCommandCount++;
}

static void knxRunCommand(uint16_t id, char *msg) {
  char name[32];
  char text[96];
  if (!heishaKnxName(id, name, sizeof(name))) {
    return;
  }
  for (char *c = msg; *c != '\0'; c++) {
    if (*c == '"' || *c == '\\' || (unsigned char)*c < 0x20) {
      *c = ' '; // text (DPT 16) goes into the log, which the web page reads as JSON
    }
  }
  if (HEISHA_KNX_ID_TABLE(id) == HEISHA_KNX_TABLE_RULE) {
    // not a heat pump command: start the rule block "on knx#<name>"
    uint8_t index = HEISHA_KNX_ID_INDEX(id);
    knxRuleValues[index] = atof(msg);
    knxRuleReceived |= (uint16_t)(1U << index);
    snprintf_P(text, sizeof(text), PSTR("KNX: received %s %s, starting rule knx#%s"), name, msg, name);
    log_message(text);
    rules_event_cb("knx#", name);
    return;
  }
  snprintf_P(text, sizeof(text), PSTR("KNX: received %s %s"), name, msg);
  log_message(text);
  send_heatpump_command(name, msg, send_command, log_message, heishamonSettings.optionalPCB);
}

// Reads the next line of a file into line (at most len - 1 characters, terminated) and
// returns its length. *complete is false when the buffer was too small and the rest of
// the line follows with the next call.
// (Not Stream::readBytesUntil(): at the end of a file without a final line break it
// waits for its timeout and yields, which is not allowed in a web server callback.)
static size_t knxReadLine(File &file, char *line, size_t len, bool *complete) {
  size_t used = 0;
  *complete = true;
  while (file.available()) {
    if (used == len - 1) {
      *complete = false;
      break;
    }
    int c = file.read();
    if (c < 0 || c == '\n') {
      break;
    }
    line[used++] = (char)c;
  }
  line[used] = '\0';
  return used;
}

// Reads a configuration file into cfg. With err == nullptr mistakes are skipped.
static bool knxReadConfig(const char *filename, HeishaKnxConfig &cfg, char *err, size_t errLen) {
  File file = LittleFS.open(filename, "r");
  if (!file) {
    if (err != nullptr) {
      snprintf_P(err, errLen, PSTR("can not open %s"), filename);
    }
    return false;
  }
  char line[96];
  char message[72];
  unsigned int lineNumber = 0;
  bool ok = true;
  while (ok && file.available()) {
    bool complete;
    knxReadLine(file, line, sizeof(line), &complete);
    lineNumber++;
    if (!complete) {
      snprintf_P(message, sizeof(message), PSTR("line too long"));
      ok = false;
    } else {
      ok = heishaKnxParseLine(cfg, line, heishaKnxResolve, message, sizeof(message));
    }
    if (!ok && err != nullptr) {
      snprintf_P(err, errLen, PSTR("line %u: %s"), lineNumber, message);
    }
  }
  file.close();
  return ok;
}

// True if the device restarted because of an exception or a watchdog.
static bool knxBootAfterCrash() {
#if defined(ESP8266)
  rst_info *info = ESP.getResetInfoPtr();
  return info->reason > 0 && info->reason < 4; // hardware watchdog, exception, software watchdog
#else
  switch (esp_reset_reason()) {
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
      return true;
    default:
      return false; // power on, software restart, brownout, USB, ...
  }
#endif
}

// A mark that survives a reset: set when KNX starts, cleared after it has run for a minute.
// A crash with the mark set may be caused by KNX; any later crash has another cause and must
// not switch KNX off.
#define KNX_START_MARK 0x4B4E5831UL
#define KNX_START_MARK_TIME 60000UL
#if defined(ESP8266)
#define KNX_RTC_OFFSET 120 // user RTC memory, in 4 byte blocks
static uint32_t knxStartMarkRead() {
  uint32_t mark = 0;
  ESP.rtcUserMemoryRead(KNX_RTC_OFFSET, &mark, sizeof(mark));
  return mark;
}
static void knxStartMarkWrite(uint32_t mark) {
  ESP.rtcUserMemoryWrite(KNX_RTC_OFFSET, &mark, sizeof(mark));
}
#else
static RTC_NOINIT_ATTR uint32_t knxStartMarkValue;
static uint32_t knxStartMarkRead() {
  return knxStartMarkValue;
}
static void knxStartMarkWrite(uint32_t mark) {
  knxStartMarkValue = mark;
}
#endif
static bool knxStartMarked = false;
static unsigned long knxStartedAt = 0;

// Starts KNX if it is enabled in the settings. Without /knx.txt the device starts with
// the default individual address and no group addresses.
static void knxStart(bool atBoot) {
  if (knx != nullptr || knxStartTried || !heishamonSettings.knx) {
    return;
  }
  knxStartTried = true;
  knxStartError[0] = '\0';
  HeishaKnxConfig *cfg = new (std::nothrow) HeishaKnxConfig();
  if (cfg == nullptr) {
    snprintf_P(knxStartError, sizeof(knxStartError), PSTR("out of memory"));
    return;
  }
  if (LittleFS.exists(HEISHA_KNX_CONFIG_FILE) && !knxReadConfig(HEISHA_KNX_CONFIG_FILE, *cfg, knxStartError, sizeof(knxStartError))) {
    // e.g. a value that no longer exists after a firmware update
    char text[96];
    snprintf_P(text, sizeof(text), PSTR("KNX: not started, %s: %s"), HEISHA_KNX_CONFIG_FILE, knxStartError);
    log_message(text);
    delete cfg;
    return;
  }
  if (atBoot && knxBootAfterCrash() && knxStartMarkRead() == KNX_START_MARK) {
    // Same protection as for the rules: after a crash within the first minute of KNX, KNX
    // stays off for this boot, so the web interface is reachable to change the configuration
    // or the firmware. The next restart starts KNX again, and so does switching KNX off and
    // on in the settings.
    knxStartMarkWrite(0);
    snprintf_P(knxStartError, sizeof(knxStartError), PSTR("not started after a crash, restart to try again"));
    log_message((char *)"KNX: not started because it crashed right after the last start");
#if defined(ESP8266)
  } else if (ESP.getMaxFreeBlockSize() < 8192) {
    // the stack needs about 5 kB in some fifty pieces; a failed allocation in there restarts the device
    snprintf_P(knxStartError, sizeof(knxStartError), PSTR("not enough free memory, restart to try again"));
#endif
  } else {
    knxStartMarkWrite(KNX_START_MARK);
    knxStartMarked = true;
    knxStartedAt = millis();
    HeishaKnxPlatform *platform = new HeishaKnxPlatform();
    if (!platform->ready()) {
      snprintf_P(knxStartError, sizeof(knxStartError), PSTR("out of memory"));
      delete platform;
    } else {
      knx = new HeishaKnx(*platform, knxCommand, knxLog);
      if (!knx->begin(*cfg)) {
        snprintf(knxStartError, sizeof(knxStartError), "%s", knx->lastError());
      }
    }
  }
  delete cfg;
}

void knxSetup() {
  knxStart(true);
}

static void knxPushStatus();

void knxLoop() {
  if (!heishamonSettings.knx) {
    // switched off in the settings: leave the bus; the KNX device itself stays until the next restart
    if (knx != nullptr && knx->networkUp()) {
      knx->network(false);
    }
    knxStartTried = false;
    return;
  }
  knxPushStatus();
  if (knx == nullptr) {
    knxStart(false); // switched on in the settings after boot
  }
  if (knx == nullptr || !knx->running()) {
    return;
  }
  static unsigned long networkChecked = 0;
  if ((unsigned long)(millis() - networkChecked) >= 250) {
    networkChecked = millis();
    bool up = knxNetworkUp();
    uint32_t address = up ? (uint32_t)knxLocalIP() : 0;
    if (knx->networkUp() && address != knxAddress) {
      knx->network(false); // lost the network or got another address: join again
    }
    if (up && !knx->networkUp()) {
      knxAddress = address;
      knx->network(true);
    }
    if (knxStartMarked && (unsigned long)(millis() - knxStartedAt) > KNX_START_MARK_TIME) {
      knxStartMarked = false;
      knxStartMarkWrite(0); // KNX has run for a minute: a crash from now on is not blamed on it
    }
  }
  knx->loop();
  while (knxCommandCount > 0) {
    uint8_t slot = knxCommandFirst;
    knxCommandFirst = (uint8_t)((knxCommandFirst + 1) % KNX_COMMAND_QUEUE);
    knxCommandCount--;
    knxRunCommand(knxCommands[slot].id, knxCommands[slot].value);
  }
}

void knxPublish(uint8_t table, unsigned int index, const char *value) {
  if (knx != nullptr) {
    knx->publish(HEISHA_KNX_ID(table, index), value);
  }
}

// ---- web -----------------------------------------------------------------------------

// Result of the last "add the one-shot rules" request, for the KNX page.
#define KNX_RULES_ADD_NONE    0
#define KNX_RULES_ADD_PENDING 1
#define KNX_RULES_ADD_OK      2
#define KNX_RULES_ADD_REFUSED 3
static uint8_t knxRulesAdd = KNX_RULES_ADD_NONE;
static uint32_t knxRulesAddAt = 0;

// The rules check runs from the timer queue after the request. It renames /rules.new to
// /rules.txt when it accepts the new rules and leaves /rules.new behind when it does not.
static const char *knxRulesAddState() {
  if (knxRulesAdd == KNX_RULES_ADD_PENDING && (uint32_t)(millis() - knxRulesAddAt) > 1500) {
    knxRulesAdd = LittleFS.exists("/rules.new") ? KNX_RULES_ADD_REFUSED : KNX_RULES_ADD_OK;
  }
  switch (knxRulesAdd) {
    case KNX_RULES_ADD_PENDING:
      return "pending";
    case KNX_RULES_ADD_OK:
      return "ok";
    case KNX_RULES_ADD_REFUSED:
      return "refused";
  }
  return "";
}

// GET /knxdata: {"status": {...}, "values": [[name, dpt], ...], "commands": [[name, dpt], ...]}
static const char *knxStateText() {
  if (!heishamonSettings.knx) {
    return "disabled";
  }
  if (knx != nullptr && knx->running()) {
    return knx->networkUp() ? "running" : "waiting for network";
  }
  return knxStartError[0] != '\0' ? "error" : "disabled";
}

// The KNX chip and tab of the start page: state and counters, every five seconds, to the open web pages.
static void knxPushStatus() {
  static unsigned long last = 0;
  if ((unsigned long)(millis() - last) < 5000) {
    return;
  }
  last = millis();
  char pa[16];
  char text[160];
  heishaKnxFormatPA(knx != nullptr ? knx->individualAddress() : HEISHA_KNX_DEFAULT_PA, pa, sizeof(pa));
  int len = snprintf_P(text, sizeof(text), PSTR("{\"data\":{\"knx\":{\"state\":\"%s\",\"pa\":\"%s\",\"sent\":%lu,\"received\":%lu,\"errors\":%lu}}}"),
                       knxStateText(), pa, knx != nullptr ? (unsigned long)knx->telegramsSent() : 0UL,
                       knx != nullptr ? (unsigned long)knx->telegramsReceived() : 0UL, knx != nullptr ? (unsigned long)knx->conversionErrors() : 0UL);
  websocket_write_all(text, len);
}

// The web server calls this from deep inside its send routine, which already holds a 1.4 kB buffer
// on the 4 kB stack of the ESP8266: the text is built on the heap, a larger stack buffer here
// overflows the stack and restarts the device.
int handleKnxData(struct webserver_t *client) {
  const unsigned int parts = heishaKnxNamesJsonParts();
  if (client->content > parts + 1) {
    return 0; // sending nothing ends the response
  }
  if (client->content == parts + 1) {
    webserver_send_content_P(client, PSTR("}"), 1);
    return 0;
  }
  char *text = (char *)malloc(HEISHA_KNX_JSON_PART_SIZE);
  if (text == NULL) {
    return -1; // closes the connection
  }

  if (client->content == 0) {
    char pa[16];
    char error[sizeof(knxStartError)];
    // the message can quote text from /knx.txt: keep the JSON valid whatever it contains
    size_t n = 0;
    for (; knxStartError[n] != '\0'; n++) {
      unsigned char c = (unsigned char)knxStartError[n];
      error[n] = (c == '"') ? '\'' : (c == '\\') ? '/' : (c < 0x20) ? ' ' : (char)c;
    }
    error[n] = '\0';
    heishaKnxFormatPA(knx != nullptr ? knx->individualAddress() : HEISHA_KNX_DEFAULT_PA, pa, sizeof(pa));
    const char *state = knxStateText();
    int len = snprintf_P(text, HEISHA_KNX_JSON_PART_SIZE,
                         PSTR("{\"status\":{\"state\":\"%s\",\"error\":\"%s\",\"enabled\":%d,\"pa\":\"%s\",\"tx\":%u,\"rx\":%u,\"sent\":%lu,\"received\":%lu,\"errors\":%lu,\"maxtx\":%d,\"maxrx\":%d,\"rulesadd\":\"%s\"},"),
                         state, error, heishamonSettings.knx ? 1 : 0, pa,
                         knx != nullptr ? (unsigned)knx->txCount() : 0U, knx != nullptr ? (unsigned)knx->rxCount() : 0U,
                         knx != nullptr ? (unsigned long)knx->telegramsSent() : 0UL, knx != nullptr ? (unsigned long)knx->telegramsReceived() : 0UL,
                         knx != nullptr ? (unsigned long)knx->conversionErrors() : 0UL, HEISHA_KNX_MAX_TX, HEISHA_KNX_MAX_RX, knxRulesAddState());
    if (len >= HEISHA_KNX_JSON_PART_SIZE) {
      len = HEISHA_KNX_JSON_PART_SIZE - 1;
    }
    webserver_send(client, 200, (char *)"application/json", 0);
    webserver_send_content(client, text, len);
  } else {
    size_t len = heishaKnxNamesJson(client->content - 1, text, HEISHA_KNX_JSON_PART_SIZE);
    webserver_send_content(client, text, len);
  }
  free(text);
  return 0;
}
// GET /knxconfig: the configuration file as it is
int handleKnxConfig(struct webserver_t *client) {
  if (client->content == 0) {
    webserver_send(client, 200, (char *)"text/plain", 0);
    return 0;
  }
  File file = LittleFS.open(HEISHA_KNX_CONFIG_FILE, "r");
  if (!file) {
    if (client->content == 1) {
      webserver_send_content_P(client, PSTR("pa=1.1.250\n"), 11); // HEISHA_KNX_DEFAULT_PA
    }
    return 0;
  }
  char buffer[KNX_FILE_CHUNK];
  size_t len = 0;
  if (file.seek((client->content - 1) * KNX_FILE_CHUNK, SeekSet)) {
    len = file.readBytes(buffer, sizeof(buffer));
  }
  file.close();
  if (len > 0) {
    webserver_send_content(client, buffer, len);
  }
  return 0;
}

// POST /saveknx: the new file arrives in pieces, is checked and then replaces the old one.
void knxSaveBegin(struct webserver_t *client) {
  LittleFS.remove(KNX_CONFIG_NEW);
  client->userdata = new File(LittleFS.open(KNX_CONFIG_NEW, "w"));
}

void knxSaveData(struct webserver_t *client, const unsigned char *data, unsigned int len) {
  File *file = (File *)client->userdata;
  if (file != nullptr && *file && len > 0) {
    // a full file system or an upload far beyond any real configuration: closing the file
    // makes knxSaveEnd() report the failure instead of storing a cut off configuration
    if (file->size() + len > KNX_CONFIG_MAX_SIZE || file->write(data, len) != len) {
      file->close();
    }
  }
}

void knxSaveAbort(struct webserver_t *client) {
  File *file = (File *)client->userdata;
  if (file != nullptr) {
    if (*file) {
      file->close();
    }
    delete file;
    client->userdata = NULL;
  }
}

int knxSaveEnd(struct webserver_t *client) {
  if (client->content != 0) {
    return 0;
  }
  bool written = (client->userdata != NULL) && (bool)(*(File *)client->userdata);
  knxSaveAbort(client); // closes the file

  char err[96] = "";
  bool ok = written;
  if (!written) {
    snprintf_P(err, sizeof(err), PSTR("could not write the file"));
  } else {
    HeishaKnxConfig *cfg = new (std::nothrow) HeishaKnxConfig();
    ok = (cfg != nullptr) && knxReadConfig(KNX_CONFIG_NEW, *cfg, err, sizeof(err));
    if (cfg == nullptr) {
      snprintf_P(err, sizeof(err), PSTR("out of memory"));
    }
    delete cfg;
  }
  if (ok) {
    // (rename replaces the old file in one step; removing it first would lose the
    // configuration if the power fails in between)
    ok = LittleFS.rename(KNX_CONFIG_NEW, HEISHA_KNX_CONFIG_FILE);
    if (!ok) {
      snprintf_P(err, sizeof(err), PSTR("could not store the file"));
    }
  } else {
    LittleFS.remove(KNX_CONFIG_NEW);
  }

  char body[112];
  int len;
  if (ok) {
    len = snprintf_P(body, sizeof(body), PSTR("OK"));
    log_message((char *)"KNX: configuration saved, restarting");
    // restart: the KNX device is built once, at boot. Not sooner: the web server needs up to two
    // seconds to get this answer out (as for /reboot)
    timerqueue_insert(5, 0, -2);
  } else {
    len = snprintf_P(body, sizeof(body), PSTR("ERROR: %s"), err);
  }
  webserver_send(client, 200, (char *)"text/plain", 0);
  webserver_send_content(client, body, len);
  return 0;
}

// True if a line of rules starts with the marker. Indentation and the amount of white
// space between the words do not matter.
static bool knxLineIsMarker(const char *line, const char *marker) {
  while (*line == ' ' || *line == '\t') {
    line++;
  }
  for (; *marker != '\0'; marker++) {
    if (*marker == ' ') {
      if (*line != ' ' && *line != '\t') {
        return false;
      }
      while (*line == ' ' || *line == '\t') {
        line++;
      }
    } else if (*line++ != *marker) {
      return false;
    }
  }
  return *line == '\0' || *line == ' ' || *line == '\t' || *line == '\r';
}

// POST /knxaddrules: add the built-in hot water one-shot rules to the device's rules.
// The new file goes through the normal rules check after this request; if it is refused
// the old rules stay. The page reads the outcome from /knxdata ("rulesadd").
int knxAddRules(struct webserver_t *client) {
  if (client->content != 0) {
    return 0;
  }
  char marker[32];
  char line[160];
  strncpy_P(marker, knxDhwOneShotMarker, sizeof(marker) - 1);
  marker[sizeof(marker) - 1] = '\0';
  bool present = false;
  bool ok = true;

  LittleFS.remove("/rules.new");
  File out = LittleFS.open("/rules.new", "w");
  File in = LittleFS.open("/rules.txt", "r");
  if (!out) {
    ok = false;
  }
  if (ok && in) { // copy the existing rules, looking for the one-shot rules on the way
    bool lineStart = true;
    while (ok && in.available()) {
      bool complete; // false: the buffer holds the first part of a longer line
      size_t len = knxReadLine(in, line, sizeof(line), &complete);
      if (lineStart && knxLineIsMarker(line, marker)) {
        present = true;
      }
      ok = out.write((const uint8_t *)line, len) == len;
      if (ok && complete) {
        ok = out.write((uint8_t)'\n') == 1; // also ends a last line that had no line break
      }
      lineStart = complete;
    }
  }
  if (in) {
    in.close();
  }
  if (ok && !present) {
    const size_t rulesLen = strlen_P(knxDhwOneShotRules);
    for (size_t pos = 0; pos < rulesLen; pos += sizeof(line)) {
      size_t len = rulesLen - pos < sizeof(line) ? rulesLen - pos : sizeof(line);
      memcpy_P(line, knxDhwOneShotRules + pos, len);
      ok = ok && out.write((const uint8_t *)line, len) == len;
    }
  }
  if (out) {
    out.close();
  }

  char body[96];
  int len;
  if (!ok) {
    LittleFS.remove("/rules.new");
    len = snprintf_P(body, sizeof(body), PSTR("ERROR: could not write the rules file"));
  } else if (present) {
    LittleFS.remove("/rules.new");
    len = snprintf_P(body, sizeof(body), PSTR("OK: the rules are already installed"));
  } else {
    timerqueue_insert(0, 1, -4); // load /rules.new like a ruleset saved on the Rules page
    knxRulesAdd = KNX_RULES_ADD_PENDING;
    knxRulesAddAt = millis();
    len = snprintf_P(body, sizeof(body), PSTR("OK: checking"));
    log_message((char *)"KNX: hot water one-shot rules handed to the rules check");
  }
  webserver_send(client, 200, (char *)"text/plain", 0);
  webserver_send_content(client, body, len);
  return 0;
}

#endif // USE_KNX
