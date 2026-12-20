#include "HeishaKnx.h"

#ifdef USE_KNX

#ifdef ARDUINO
  #include <knx.h> // makes the Arduino build find the thelsing/knx library
#endif
#include "knx/bau57B0.h"
#include "knx/bits.h"
#include "knx/group_object.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if MASK_VERSION != 0x57B0
  #error "HeishaMon KNX needs the KNX IP device stack: build with -DMASK_VERSION=0x57B0"
#endif
#ifndef KNX_NO_AUTOMATIC_GLOBAL_INSTANCE
  #error "Build with -DKNX_NO_AUTOMATIC_GLOBAL_INSTANCE: HeishaMon creates the KNX device only when KNX is enabled"
#endif
#if (HEISHA_KNX_MAX_TX + HEISHA_KNX_MAX_RX) > 250
  #error "Too many KNX group objects"
#endif

// Group object descriptor flags (group object table, high byte)
#define GO_FLAG_TRANSMIT 0x4000
#define GO_FLAG_WRITE    0x1000
#define GO_FLAG_READ     0x0800
#define GO_FLAG_COMM     0x0400
#define GO_PRIORITY_LOW  0x0300

// Room for the stack's own bookkeeping in front of the tables (measured: below 200 bytes).
#define TABLE_MEMORY_OVERHEAD 384

static HeishaKnx *instance = nullptr;

static void groupObjectCallback(GroupObject &go) {
  if (instance != nullptr) {
    instance->groupObjectUpdated(go);
  }
}

// ---- datapoint types ----------------------------------------------------------

// Size code of a group object as used in the group object table, -1 if unsupported.
static int dptSizeCode(uint8_t main) {
  switch (main) {
    case 1:
      return 0; // 1 bit
    case 5:
    case 6:
    case 17:
    case 18:
    case 20:
      return 7; // 1 byte
    case 7:
    case 8:
    case 9:
      return 8; // 2 bytes
    case 12:
    case 13:
    case 14:
      return 10; // 4 bytes
    case 16:
      return 14; // 14 bytes
  }
  return -1;
}

// The sub numbers the stack's converters (thelsing/knx 1.5.0, dptconvert.cpp) knew. HeishaKnx
// converts by itself (encode/decode below), with the stack's results, to keep those converters
// for every datapoint type out of the firmware.
bool heishaKnxDptSupported(uint8_t main, uint16_t sub) {
  switch (main) {
    case 1:
      return sub >= 1 && sub <= 23 && sub != 20;
    case 5:
      return sub == 1 || (sub >= 3 && sub <= 6) || sub == 10;
    case 6:
      return sub == 1 || sub == 10 || sub == 20;
    case 7: // (not 7.002-7.007: time periods, which the stack shifted by the time zone)
      return sub == 1 || (sub >= 10 && sub <= 13) || sub == 600;
    case 8:
      return (sub >= 1 && sub <= 7) || sub == 10 || sub == 11;
    case 9:
      return (sub >= 1 && sub <= 11) || (sub >= 20 && sub <= 29);
    case 12:
    case 17:
    case 18:
      return sub == 1;
    case 13:
      return sub == 1 || sub == 2 || (sub >= 10 && sub <= 15) || sub == 100;
    case 14:
      return sub <= 79;
    case 16:
      return sub <= 1;
    case 20:
      return true;
  }
  return false;
}

// The whole number a value stands for (the fraction cut off) if it lies in [lo, hi], as 32 bits.
static bool wholeNumber(double number, double lo, double hi, uint32_t *raw) {
  if (!(number > lo - 1 && number < hi + 1)) {
    return false; // also "nan"
  }
  *raw = (number < 0) ? (uint32_t)(int32_t)number : (uint32_t)number;
  return true;
}

// DPT 9, 2 byte float: 0.01 * mantissa * 2^exponent with a 12 bit signed mantissa. Like the
// stack: the smallest exponent for which the mantissa, rounded half away from zero in single
// precision, stays below 2048, and the stack's limits. (Except at the very bottom: the stack
// allows down to -671088.64, which needs an exponent that does not fit and went out as -10.24.
// Here the range ends at -670760, the lowest value of the other subtypes.)
static bool encodeFloat16(double number, uint16_t sub, uint32_t *raw) {
  double lowest = -670760.0;
  switch (sub) {
    case 1:
      lowest = -273.0;
      break;
    case 2: case 3: case 10: case 11: case 20: case 21: case 22: case 23: case 24: case 25:
      lowest = -670760.0;
      break;
    case 4: case 5: case 6: case 7: case 8: case 28:
      lowest = 0.0;
      break;
    case 27:
      lowest = -459.6;
      break;
  }
  if (!(number >= lowest && number <= 670433.28)) {
    return false; // also "nan"
  }
  float scaled = (float)(fabs(number) * 100.0);
  int exponent = 0;
  int mantissa;
  while ((mantissa = (int)roundf(scaled)) >= 2048) {
    scaled /= 2;
    exponent++;
  }
  if (number < 0) {
    mantissa = -mantissa;
  }
  *raw = ((uint32_t)mantissa & 0x87FF) | ((uint32_t)(exponent << 11) & 0x7800);
  return true;
}

// ---- text helpers -------------------------------------------------------------

// Parses an unsigned decimal number and moves *text behind it.
static bool parseNumber(const char **text, unsigned long max, unsigned long *value) {
  const char *p = *text;
  unsigned long v = 0;
  int digits = 0;
  while (*p >= '0' && *p <= '9') {
    v = v * 10 + (unsigned long)(*p - '0');
    if (v > 65535UL) {
      return false;
    }
    p++;
    digits++;
  }
  if (digits == 0 || v > max) {
    return false;
  }
  *text = p;
  *value = v;
  return true;
}

bool heishaKnxParseGA(const char *text, uint16_t *ga) {
  unsigned long a, b, c;
  if (!parseNumber(&text, 31, &a) || *text++ != '/') {
    return false;
  }
  if (!parseNumber(&text, 2047, &b)) {
    return false;
  }
  uint16_t value;
  if (*text == '/') { // three level: main/middle/sub
    text++;
    if (b > 7 || !parseNumber(&text, 255, &c)) {
      return false;
    }
    value = (uint16_t)((a << 11) | (b << 8) | c);
  } else { // two level: main/sub
    value = (uint16_t)((a << 11) | b);
  }
  if (*text != '\0' || value == 0) {
    return false;
  }
  *ga = value;
  return true;
}

bool heishaKnxParsePA(const char *text, uint16_t *pa) {
  unsigned long a, b, c;
  if (!parseNumber(&text, 15, &a) || *text++ != '.') {
    return false;
  }
  if (!parseNumber(&text, 15, &b) || *text++ != '.') {
    return false;
  }
  if (!parseNumber(&text, 255, &c) || *text != '\0') {
    return false;
  }
  *pa = (uint16_t)((a << 12) | (b << 8) | c);
  return true;
}

bool heishaKnxParseDpt(const char *text, uint8_t *main, uint16_t *sub) {
  unsigned long a, b = 0;
  if (!parseNumber(&text, 255, &a)) {
    return false;
  }
  if (*text == '.') {
    text++;
    if (!parseNumber(&text, 65535, &b)) {
      return false;
    }
  } else if (a == 1 || a == 9) {
    b = 1; // "1" and "9" mean 1.001 and 9.001
  }
  if (*text != '\0') {
    return false;
  }
  *main = (uint8_t)a;
  *sub = (uint16_t)b;
  return true;
}

void heishaKnxFormatGA(uint16_t ga, char *buf, size_t len) {
  snprintf(buf, len, "%u/%u/%u", (unsigned)(ga >> 11), (unsigned)((ga >> 8) & 7), (unsigned)(ga & 0xFF));
}

void heishaKnxFormatPA(uint16_t pa, char *buf, size_t len) {
  snprintf(buf, len, "%u.%u.%u", (unsigned)(pa >> 12), (unsigned)((pa >> 8) & 15), (unsigned)(pa & 0xFF));
}

// ---- message texts -------------------------------------------------------------

// On the ESP8266 a plain string literal occupies RAM. The messages of this file (about
// 1 kB) stay in flash with T("...") and are copied out with copyText() when needed.
#if defined(ESP8266)
#include <pgmspace.h>
#define T(text) PSTR(text)
#else
#define T(text) (text)
#endif

static void copyText(char *to, size_t len, const char *text) {
  if (to == nullptr || len == 0) {
    return;
  }
#if defined(ESP8266)
  strncpy_P(to, text, len - 1);
#else
  strncpy(to, text, len - 1);
#endif
  to[len - 1] = '\0';
}

// ---- configuration file -------------------------------------------------------

static void setError(char *err, size_t errLen, const char *message, const char *detail) {
  copyText(err, errLen, message);
  if (err != nullptr && detail != nullptr) {
    size_t used = strlen(err);
    snprintf(err + used, errLen - used, " '%s'", detail);
  }
}

// Copies the next comma separated field of *text into field, trimmed. Returns false for
// an empty field and for one that does not fit; field then holds "" or the part that fits.
static bool nextField(const char **text, char *field, size_t fieldLen) {
  const char *p = *text;
  while (*p == ' ' || *p == '\t') {
    p++;
  }
  const char *end = strchr(p, ',');
  size_t len = (end != nullptr) ? (size_t)(end - p) : strlen(p);
  *text = (end != nullptr) ? end + 1 : p + len;
  while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t' || p[len - 1] == '\r')) {
    len--;
  }
  const bool ok = (len > 0 && len < fieldLen);
  if (len >= fieldLen) {
    len = fieldLen - 1;
  }
  memcpy(field, p, len);
  field[len] = '\0';
  return ok;
}

// Error for a field of a tx/rx line: `missing` if it is empty, else `invalid` with its text.
static void setFieldError(char *err, size_t errLen, const char *field, const char *missing, const char *invalid) {
  if (field[0] == '\0') {
    setError(err, errLen, missing, nullptr);
  } else {
    setError(err, errLen, invalid, field);
  }
}

static bool groupAddressUsed(const HeishaKnxConfig &cfg, uint16_t ga) {
  for (uint8_t i = 0; i < cfg.txCount; i++) {
    if (cfg.tx[i].ga == ga) {
      return true;
    }
  }
  for (uint8_t i = 0; i < cfg.rxCount; i++) {
    if (cfg.rx[i].ga == ga) {
      return true;
    }
  }
  return false;
}

bool heishaKnxParseLine(HeishaKnxConfig &cfg, const char *line, HeishaKnxResolveFn resolve, char *err, size_t errLen) {
  while (*line == ' ' || *line == '\t') {
    line++;
  }
  if (*line == '\0' || *line == '\r' || *line == '#') {
    return true;
  }
  const char *equals = strchr(line, '=');
  if (equals == nullptr) {
    setError(err, errLen, T("expected key=value"), nullptr);
    return false;
  }
  size_t keyLen = (size_t)(equals - line);
  while (keyLen > 0 && (line[keyLen - 1] == ' ' || line[keyLen - 1] == '\t')) {
    keyLen--;
  }
  const char *value = equals + 1;
  char field[48];

  if (keyLen == 7 && strncmp(line, "enabled", 7) == 0) {
    return true; // from the first version of the file; KNX is switched on in the settings
  }

  if (keyLen == 2 && strncmp(line, "pa", 2) == 0) {
    if (!nextField(&value, field, sizeof(field)) || !heishaKnxParsePA(field, &cfg.pa)) {
      setError(err, errLen, T("invalid individual address (use area.line.device, for example 1.1.250)"), nullptr);
      return false;
    }
    return true;
  }

  bool tx = (keyLen == 2 && strncmp(line, "tx", 2) == 0);
  bool rx = (keyLen == 2 && strncmp(line, "rx", 2) == 0);
  if (!tx && !rx) {
    setError(err, errLen, T("unknown setting"), nullptr);
    return false;
  }

  HeishaKnxEntry entry;
  if (!nextField(&value, field, sizeof(field)) || resolve == nullptr || !resolve(rx, field, &entry.id)) {
    setFieldError(err, errLen, field, rx ? T("no command selected") : T("no value selected"), rx ? T("unknown command") : T("unknown value"));
    return false;
  }
  if (!nextField(&value, field, sizeof(field)) || !heishaKnxParseDpt(field, &entry.dptMain, &entry.dptSub) || !heishaKnxDptSupported(entry.dptMain, entry.dptSub)) {
    setFieldError(err, errLen, field, T("no datapoint type"), T("unsupported datapoint type"));
    return false;
  }
  if (!nextField(&value, field, sizeof(field)) || !heishaKnxParseGA(field, &entry.ga) || *value != '\0') {
    setFieldError(err, errLen, field, T("no group address"), T("invalid group address"));
    return false;
  }
  if (groupAddressUsed(cfg, entry.ga)) {
    setError(err, errLen, T("group address is used more than once"), field);
    return false;
  }
  if (tx) {
    if (cfg.txCount >= HEISHA_KNX_MAX_TX) {
      setError(err, errLen, T("too many values to send"), nullptr);
      return false;
    }
    cfg.tx[cfg.txCount++] = entry;
  } else {
    if (cfg.rxCount >= HEISHA_KNX_MAX_RX) {
      setError(err, errLen, T("too many commands to receive"), nullptr);
      return false;
    }
    cfg.rx[cfg.rxCount++] = entry;
  }
  return true;
}

bool heishaKnxParseConfig(const char *text, HeishaKnxConfig &cfg, HeishaKnxResolveFn resolve, char *err, size_t errLen) {
  char line[96];
  unsigned int lineNumber = 0;
  while (*text != '\0') {
    const char *end = strchr(text, '\n');
    size_t len = (end != nullptr) ? (size_t)(end - text) : strlen(text);
    lineNumber++;
    char message[72];
    bool ok = (len < sizeof(line));
    if (ok) {
      memcpy(line, text, len);
      line[len] = '\0';
      ok = heishaKnxParseLine(cfg, line, resolve, message, sizeof(message));
    } else {
      copyText(message, sizeof(message), T("line too long"));
    }
    if (!ok) {
      if (err != nullptr && errLen > 0) {
        snprintf(err, errLen, "line %u: %s", lineNumber, message);
      }
      return false;
    }
    text += len;
    if (*text == '\n') {
      text++;
    }
  }
  return true;
}

// ---- the KNX device -----------------------------------------------------------

size_t HeishaKnx::tableMemorySize() {
  // address table 2 + 2n, association table 2 + 4n, group object table 2 + 2n; each 4 byte aligned
  const size_t n = HEISHA_KNX_MAX_TX + HEISHA_KNX_MAX_RX;
  return TABLE_MEMORY_OVERHEAD + 8 * n + 16;
}

HeishaKnx::HeishaKnx(Platform &platform, CommandFn command, LogFn log)
  : _platform(platform), _command(command), _log(log) {
  _pending = 0;
  _error[0] = '\0';
}

void HeishaKnx::fail(const char *message) {
  copyText(_error, sizeof(_error), message);
  if (_log != nullptr) {
    char text[96];
    snprintf(text, sizeof(text), "KNX: %s", _error);
    _log(text);
  }
}

bool HeishaKnx::loadControl(int objectType, const uint8_t *event) {
  uint8_t data[10];
  memcpy(data, event, sizeof(data));
  uint8_t count = 1;
  _bau->propertyValueWrite((ObjectType)objectType, 0, PID_LOAD_STATE_CONTROL, count, 1, data, sizeof(data));
  return count == 1;
}

// Loads one of the stack's tables the way ETS does: start loading, allocate, write, complete.
bool HeishaKnx::loadTable(int objectType, const uint8_t *data, uint32_t size) {
  uint8_t event[10] = { 0 };

  event[0] = LE_START_LOADING;
  if (!loadControl(objectType, event)) {
    return false;
  }

  event[0] = LE_ADDITIONAL_LOAD_CONTROLS;
  event[1] = 0x0B; // allocate table memory
  pushInt(size, event + 2);
  if (!loadControl(objectType, event)) {
    return false;
  }

  if (size > 0) {
    uint8_t count = 1;
    uint8_t *reference = nullptr;
    uint32_t length = 0;
    _bau->propertyValueRead((ObjectType)objectType, 0, PID_TABLE_REFERENCE, count, 1, &reference, length);
    if (reference == nullptr || count != 1 || length != 4) {
      delete[] reference;
      return false;
    }
    uint32_t address = getInt(reference);
    delete[] reference;
    _bau->memory().writeMemory(address, size, const_cast<uint8_t *>(data));
  }

  memset(event, 0, sizeof(event));
  event[0] = LE_LOAD_COMPLETED;
  return loadControl(objectType, event);
}

bool HeishaKnx::begin(const HeishaKnxConfig &cfg) {
  if (_bau != nullptr || instance != nullptr) {
    fail(T("already started"));
    return false;
  }
  if (cfg.txCount > HEISHA_KNX_MAX_TX || cfg.rxCount > HEISHA_KNX_MAX_RX) {
    fail(T("too many group addresses"));
    return false;
  }

  _txCount = cfg.txCount;
  _rxCount = cfg.rxCount;
  _pa = cfg.pa;
  memcpy(_entries, cfg.tx, sizeof(HeishaKnxEntry) * _txCount);
  memcpy(_entries + _txCount, cfg.rx, sizeof(HeishaKnxEntry) * _rxCount);
  const uint16_t count = (uint16_t)(_txCount + _rxCount);

  for (uint16_t i = 0; i < count; i++) {
    if (dptSizeCode(_entries[i].dptMain) < 0 || _entries[i].ga == 0) {
      fail(T("invalid group address configuration"));
      return false;
    }
    for (uint16_t j = 0; j < i; j++) {
      if (_entries[j].ga == _entries[i].ga) {
        fail(T("group address is used more than once"));
        return false;
      }
    }
  }

  _bau = new Bau57B0(_platform);
  DeviceObject &device = _bau->deviceObject();
  static const uint8_t hardwareType[LEN_HARDWARE_TYPE] = { 0x00, 0x00, 'H', 'M', 0x00, 0x01 };
  device.manufacturerId(0xfa); // KNX association: "not assigned", as used by all open source devices
  device.bauNumber(_platform.uniqueSerialNumber());
  device.hardwareType(hardwareType);
  device.version(1);
  _bau->readMemory(); // prepares the (empty) table memory
  device.individualAddress(_pa);

  // Group object i + 1 <-> group address i + 1, one to one.
  uint8_t table[2 + 4 * (HEISHA_KNX_MAX_TX + HEISHA_KNX_MAX_RX)];
  bool ok = true;

  uint8_t *p = pushWord(count, table);
  for (uint16_t i = 0; i < count; i++) {
    uint16_t descriptor = (uint16_t)(GO_FLAG_COMM | GO_PRIORITY_LOW | dptSizeCode(_entries[i].dptMain));
    descriptor |= (i < _txCount) ? (GO_FLAG_TRANSMIT | GO_FLAG_READ) : GO_FLAG_WRITE;
    p = pushWord(descriptor, p);
  }
  ok = ok && loadTable(OT_GRP_OBJ_TABLE, table, (uint32_t)(p - table));

  p = pushWord(count, table);
  for (uint16_t i = 0; i < count; i++) {
    p = pushWord(_entries[i].ga, p);
  }
  ok = ok && loadTable(OT_ADDR_TABLE, table, (uint32_t)(p - table));

  p = pushWord(count, table);
  for (uint16_t i = 0; i < count; i++) {
    p = pushWord((uint16_t)(i + 1), p); // connection number (index in the address table)
    p = pushWord((uint16_t)(i + 1), p); // group object number
  }
  ok = ok && loadTable(OT_ASSOC_TABLE, table, (uint32_t)(p - table));

  ok = ok && loadTable(OT_APPLICATION_PROG, nullptr, 0); // no ETS parameters

  if (!ok || !_bau->configured()) {
    fail(T("could not load the KNX tables"));
    return false;
  }

  instance = this;
#ifdef SMALL_GROUPOBJECT
  GroupObject::classCallback(groupObjectCallback);
#else
  for (uint16_t i = 0; i < count; i++) {
    _bau->groupObjectTable().get((uint16_t)(i + 1)).callback(groupObjectCallback);
  }
#endif

  _running = true;
  if (_log != nullptr) {
    char pa[16];
    char text[96];
    heishaKnxFormatPA(_pa, pa, sizeof(pa));
    char format[80];
    copyText(format, sizeof(format), T("KNX: started as %s, sending %u values, listening on %u group addresses"));
    snprintf(text, sizeof(text), format, pa, (unsigned)_txCount, (unsigned)_rxCount);
    _log(text);
  }
  return true;
}

void HeishaKnx::network(bool up) {
  if (!_running || up == _netUp) {
    return;
  }
  _netUp = up;
  _bau->enabled(up); // joins or leaves the KNX multicast group
  if (up) {
    // A telegram that went out while the connection was breaking down is lost without a trace,
    // and other devices may have missed changes: announce every known value again.
    for (uint8_t i = 0; i < _txCount; i++) {
      if (_bau->groupObjectTable().get((uint16_t)(i + 1)).initialized()) {
        _pending |= (uint64_t)1 << i;
      }
    }
  }
  if (_log != nullptr) {
    char text[40];
    copyText(text, sizeof(text), up ? T("KNX: network up, joined 224.0.23.12") : T("KNX: network down"));
    _log(text);
  }
}

void HeishaKnx::loop() {
  if (!_running || !_netUp) {
    return;
  }
  _bau->loop();

  // release one changed value at a time so a burst can not exceed the bus rate limit
  if (_pending == 0 || (uint32_t)(millis() - _lastSend) < HEISHA_KNX_SEND_INTERVAL) {
    return;
  }
  uint8_t i = _nextPending;
  for (uint8_t n = 0; n < _txCount; n++, i++) {
    if (i >= _txCount) {
      i = 0;
    }
    if (!((_pending >> i) & 1)) {
      continue;
    }
    GroupObject &go = _bau->groupObjectTable().get((uint16_t)(i + 1));
    // (On KNX IP the stack sends synchronously and leaves the object in "Transmitting"
    // afterwards, so only "WriteRequest" means that a telegram is still waiting.)
    if (go.commFlag() == WriteRequest) {
      continue;
    }
    _pending &= ~((uint64_t)1 << i);
    _nextPending = (uint8_t)(i + 1);
    _lastSend = millis();
    _sent++;
    go.objectWritten();
    return;
  }
}

// A value as the bytes of its datapoint type (length: 1, 2, 4 or 14), with the results of the
// stack's converters (tests/knx checks them): whole number types cut the fraction off and
// refuse values beyond their range, x.001 and x.003 of the 1 byte types scale to 255.
bool HeishaKnx::encode(const HeishaKnxEntry &entry, const char *value, uint8_t *payload, size_t length) {
  const uint16_t sub = entry.dptSub;
  if (entry.dptMain == 16) {
    // 14 characters, 7 bit ASCII, filled up with 0
    char c = 1;
    for (size_t i = 0; i < length; i++) {
      if (c != '\0') {
        c = value[i];
      }
      payload[i] = ((unsigned char)c > 127) ? '?' : (uint8_t)c;
    }
    return true;
  }
  char *end = nullptr;
  double number = strtod(value, &end);
  if (end == value) {
    return false; // not a number, e.g. "unknown"
  }
  uint32_t raw = 0; // the payload, big endian
  bool ok = true;
  switch (entry.dptMain) {
    case 1:
      raw = (number != 0);
      break;
    case 18:  // 18.001 scene control: the "learn" bit
      raw = (number != 0) ? 0x80 : 0;
      break;
    case 5:
    case 20:  // the stack treated 20.xxx like 5.xxx, scaling included
      if (sub == 1 || sub == 3) {
        const double full = (sub == 1) ? 100.0 : 360.0;
        // (not like the stack here: it sent a value just below zero as 0xFF, the full scale)
        if (!(number > -1 && number <= full)) {
          return false;
        }
        raw = (number > 0) ? (uint32_t)round(number * 255.0 / full) : 0;
      } else {
        ok = wholeNumber(number, 0, (sub == 6) ? 254 : 255, &raw);
      }
      break;
    case 6:
      if (sub == 20) {
        raw = (number != 0) ? 0x80 : 0; // 6.020 status: the stack sets the first status bit
      } else {
        ok = wholeNumber(number, -128, 127, &raw);
      }
      break;
    case 7:
      ok = wholeNumber(number, 0, 65535, &raw);
      break;
    case 8:
      if (sub == 10) { // 0.01 %, cut off like the stack: 1.15 becomes 114
        if (!(number >= -327.68 && number <= 327.67)) {
          return false;
        }
        raw = (uint32_t)(int32_t)(number * 100.0);
      } else {
        ok = wholeNumber(number, -32768, 32767, &raw);
      }
      break;
    case 9:
      ok = encodeFloat16(number, sub, &raw);
      break;
    case 12:
      ok = wholeNumber(number, 0, 4294967295.0, &raw);
      break;
    case 13:
      ok = wholeNumber(number, -2147483648.0, 2147483647.0, &raw);
      break;
    case 14: { // IEEE 754 single; the stack's limits let "nan" and values beyond a float pass
      if (number < -0x1p278 || number > 0x1.fffffcp277) {
        return false;
      }
      float f = (float)number;
      memcpy(&raw, &f, sizeof(raw));
      break;
    }
    case 17:
      ok = wholeNumber(number, 0, 63, &raw);
      break;
    default:
      return false;
  }
  for (size_t i = length; ok && i-- > 0; raw >>= 8) {
    payload[i] = (uint8_t)raw;
  }
  return ok;
}

void HeishaKnx::publish(uint16_t id, const char *value) {
  if (!_running || value == nullptr) {
    return;
  }
  for (uint8_t i = 0; i < _txCount; i++) {
    if (_entries[i].id != id) {
      continue;
    }
    GroupObject &go = _bau->groupObjectTable().get((uint16_t)(i + 1));
    uint8_t payload[15] = { 0 };
    size_t length = go.valueSize();
    if (length > sizeof(payload) || !encode(_entries[i], value, payload, length)) {
      _errors++;
      continue;
    }
    if (go.initialized() && memcmp(go.valueRef(), payload, length) == 0) {
      continue; // the bus already has this value
    }
    memcpy(go.valueRef(), payload, length);
    if (!go.initialized()) {
      go.commFlag(Ok); // the object now answers read requests
    }
    _pending |= (uint64_t)1 << i;
  }
}

// The value of a received telegram as text, read the way the stack's converters read it.
bool HeishaKnx::decode(const HeishaKnxEntry &entry, GroupObject &go, char *value, size_t length) {
  const uint8_t *data = go.valueRef();
  size_t n = go.valueSize();
  if (entry.dptMain == 16) {
    // 14 characters, not necessarily terminated on the bus
    if (n >= length) {
      n = length - 1;
    }
    memcpy(value, data, n);
    value[n] = '\0';
    return true;
  }
  uint32_t raw = 0; // the payload, big endian
  for (size_t i = 0; i < n && i < 4; i++) {
    raw = (raw << 8) | data[i];
  }
  const uint16_t sub = entry.dptSub;
  double number;
  switch (entry.dptMain) {
    case 1:
      number = raw & 1;
      break;
    case 5:
    case 20:
      if (sub == 1 || sub == 3) {
        // rounded to whole percent or degrees (no ties: 255 is odd). (Not like the stack
        // here: it handed out angles above 255 degrees modulo 256.)
        number = (raw * (sub == 1 ? 200 : 720) + 255) / 510;
      } else if (sub == 6 && raw == 0xFF) {
        return false;
      } else {
        number = raw;
      }
      break;
    case 6:
      number = (int8_t)raw;
      if (sub == 20) {
        number = raw >> 7;
      }
      break;
    case 8:
      number = (int16_t)raw;
      if (sub == 10) {
        number /= 100.0;
      }
      break;
    case 9: { // 0.01 * mantissa * 2^exponent, 12 bit signed mantissa
      int mantissa = (int)(raw & 0x7FF) - ((raw & 0x8000) ? 2048 : 0);
      number = mantissa * 0.01 * (1 << ((raw >> 11) & 0x0F));
      break;
    }
    case 13:
      number = (int32_t)raw;
      break;
    case 14: {
      float f;
      memcpy(&f, &raw, sizeof(f));
      number = f;
      break;
    }
    case 17:
      number = raw & 0x3F;
      break;
    case 18:
      number = raw >> 7;
      break;
    default: // 7, 12
      number = raw;
  }
  if (!isfinite(number) || (entry.dptMain == 9 && number > 670000)) {
    return false; // not a number, or the "invalid" value of DPT 9 (0x7FFF)
  }
  if (entry.dptMain == 14) {
    // 4 byte float: as received, with the digits a float carries ("21.25", "0.04", "21")
    snprintf(value, length, "%.6g", number);
    return true;
  }
  // HeishaMon commands take whole numbers as "21", not "21.0". The other types carry whole
  // numbers or coarse steps (DPT 9 has steps of up to 0.04 around 48.5, which arrives as
  // 48.52; DPT 5.001 has steps of 0.4 %), so one decimal is all that is meaningful.
  // ("%.0f" and not a conversion to long: DPT 12 goes up to 4294967295.)
  double rounded = floor(number + 0.5);
  if (fabs(number - rounded) < 0.05) {
    snprintf(value, length, "%.0f", rounded);
  } else {
    snprintf(value, length, "%.1f", number);
  }
  return true;
}

void HeishaKnx::groupObjectUpdated(GroupObject &go) {
  if (go.commFlag() != Updated) {
    return; // our own telegram going out
  }
  go.commFlag(Ok);
  uint16_t index = (uint16_t)(go.asap() - 1);
  if (index < _txCount || index >= (uint16_t)(_txCount + _rxCount)) {
    return;
  }
  _received++;
  char value[32];
  if (!decode(_entries[index], go, value, sizeof(value))) {
    _errors++;
    return;
  }
  if (_command != nullptr) {
    _command(_entries[index].id, value);
  }
}

#endif // USE_KNX
