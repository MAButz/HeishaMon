// Names of the HeishaMon values and commands that can be linked to KNX group
// addresses, taken from the same tables MQTT uses (decode.h / commands.h).

#ifdef USE_KNX

#include <Arduino.h>
#include "HeishaKnx.h"
#include "commands.h"
#include "decode.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NUMBER_OF_COMMANDS (sizeof(commands) / sizeof(commands[0]))
#define NUMBER_OF_OPT_COMMANDS (sizeof(optionalCommands) / sizeof(optionalCommands[0]))

static const char *const ruleNames[] = { HEISHA_KNX_RULE_NAMES };
#define NUMBER_OF_RULES (sizeof(ruleNames) / sizeof(ruleNames[0]))
static_assert(NUMBER_OF_RULES == HEISHA_KNX_RULE_COUNT, "HEISHA_KNX_RULE_COUNT does not match HEISHA_KNX_RULE_NAMES");

int heishaKnxRuleIndex(const char *name, size_t len) {
  for (unsigned int i = 0; i < NUMBER_OF_RULES; i++) {
    if (strlen(ruleNames[i]) == len && strncmp(ruleNames[i], name, len) == 0) {
      return (int)i;
    }
  }
  return -1;
}

unsigned int heishaKnxTableSize(uint8_t table) {
  switch (table) {
    case HEISHA_KNX_TABLE_TOP:
      return NUMBER_OF_TOPICS;
    case HEISHA_KNX_TABLE_XTOP:
      return NUMBER_OF_TOPICS_EXTRA;
    case HEISHA_KNX_TABLE_OPT:
      return NUMBER_OF_OPT_TOPICS;
    case HEISHA_KNX_TABLE_CMD:
      return NUMBER_OF_COMMANDS;
    case HEISHA_KNX_TABLE_OPTCMD:
      return NUMBER_OF_OPT_COMMANDS;
    case HEISHA_KNX_TABLE_RULE:
      return NUMBER_OF_RULES;
  }
  return 0;
}

bool heishaKnxName(uint16_t id, char *buf, size_t len) {
  uint8_t table = HEISHA_KNX_ID_TABLE(id);
  uint8_t index = HEISHA_KNX_ID_INDEX(id);
  if (len == 0 || index >= heishaKnxTableSize(table)) {
    return false;
  }
  switch (table) {
    case HEISHA_KNX_TABLE_TOP:
      snprintf_P(buf, len, PSTR("%s"), topics[index]);
      return true;
    case HEISHA_KNX_TABLE_XTOP:
      snprintf_P(buf, len, PSTR("%s"), xtopics[index]);
      return true;
    case HEISHA_KNX_TABLE_OPT:
      snprintf_P(buf, len, PSTR("%s"), optTopics[index]);
      return true;
    case HEISHA_KNX_TABLE_CMD: {
        cmdStruct tmp;
        memcpy_P(&tmp, &commands[index], sizeof(tmp));
        snprintf(buf, len, "%s", tmp.name);
        return true;
      }
    case HEISHA_KNX_TABLE_OPTCMD: {
        optCmdStruct tmp;
        memcpy_P(&tmp, &optionalCommands[index], sizeof(tmp));
        snprintf(buf, len, "%s", tmp.name);
        return true;
      }
    case HEISHA_KNX_TABLE_RULE:
      snprintf(buf, len, "%s", ruleNames[index]);
      return true;
  }
  return false;
}

// Compares a name with entry `index` of a table, without copying it out of flash.
static bool nameIs(uint8_t table, unsigned int index, const char *name) {
  switch (table) {
    case HEISHA_KNX_TABLE_TOP:
      return strcmp_P(name, topics[index]) == 0;
    case HEISHA_KNX_TABLE_XTOP:
      return strcmp_P(name, xtopics[index]) == 0;
    case HEISHA_KNX_TABLE_OPT:
      return strcmp_P(name, optTopics[index]) == 0;
    case HEISHA_KNX_TABLE_CMD:
      return strcmp_P(name, commands[index].name) == 0;
    case HEISHA_KNX_TABLE_OPTCMD:
      return strcmp_P(name, optionalCommands[index].name) == 0;
    case HEISHA_KNX_TABLE_RULE:
      return strcmp(name, ruleNames[index]) == 0;
  }
  return false;
}

bool heishaKnxCommandUsable(uint16_t id) {
  uint8_t table = HEISHA_KNX_ID_TABLE(id);
  uint8_t index = HEISHA_KNX_ID_INDEX(id);
  if (index >= heishaKnxTableSize(table)) {
    return false;
  }
  return !(table == HEISHA_KNX_TABLE_CMD && nameIs(table, index, "SetCurves")); // takes a JSON document
}

// "TOP5", "XTOP1" and "OPT2" are accepted next to the topic names.
static bool resolveNumbered(const char *name, const char *prefix, uint8_t table, uint16_t *id) {
  size_t prefixLen = strlen(prefix);
  if (strncmp(name, prefix, prefixLen) != 0 || name[prefixLen] < '0' || name[prefixLen] > '9') {
    return false;
  }
  char *end = nullptr;
  unsigned long index = strtoul(name + prefixLen, &end, 10);
  if (*end != '\0' || index >= heishaKnxTableSize(table)) {
    return false;
  }
  *id = HEISHA_KNX_ID(table, index);
  return true;
}

bool heishaKnxResolve(bool rx, const char *name, uint16_t *id) {
  static const uint8_t valueTables[] = { HEISHA_KNX_TABLE_TOP, HEISHA_KNX_TABLE_XTOP, HEISHA_KNX_TABLE_OPT };
  static const uint8_t commandTables[] = { HEISHA_KNX_TABLE_CMD, HEISHA_KNX_TABLE_OPTCMD, HEISHA_KNX_TABLE_RULE };
  const uint8_t *tables = rx ? commandTables : valueTables;
  const uint8_t tableCount = rx ? sizeof(commandTables) : sizeof(valueTables);

  for (uint8_t t = 0; t < tableCount; t++) {
    unsigned int size = heishaKnxTableSize(tables[t]);
    for (unsigned int i = 0; i < size; i++) {
      uint16_t candidateId = HEISHA_KNX_ID(tables[t], i);
      if (nameIs(tables[t], i, name)) {
        if (rx && !heishaKnxCommandUsable(candidateId)) {
          return false;
        }
        *id = candidateId;
        return true;
      }
    }
  }
  if (rx) {
    return false;
  }
  return resolveNumbered(name, "TOP", HEISHA_KNX_TABLE_TOP, id)
         || resolveNumbered(name, "XTOP", HEISHA_KNX_TABLE_XTOP, id)
         || resolveNumbered(name, "OPT", HEISHA_KNX_TABLE_OPT, id);
}

// ---- the selectable names as JSON, for the web page ----------------------------

#define NAMES_PER_PART 8

static const uint8_t jsonTables[] = { HEISHA_KNX_TABLE_TOP, HEISHA_KNX_TABLE_XTOP, HEISHA_KNX_TABLE_OPT,
                                      HEISHA_KNX_TABLE_CMD, HEISHA_KNX_TABLE_OPTCMD, HEISHA_KNX_TABLE_RULE };

unsigned int heishaKnxNamesJsonParts() {
  unsigned int total = 0;
  for (uint8_t t = 0; t < sizeof(jsonTables); t++) {
    total += heishaKnxTableSize(jsonTables[t]);
  }
  return (total + NAMES_PER_PART - 1) / NAMES_PER_PART;
}

static bool jsonUsable(uint8_t table, unsigned int index) {
  return table < HEISHA_KNX_TABLE_CMD || heishaKnxCommandUsable(HEISHA_KNX_ID(table, index));
}

size_t heishaKnxNamesJson(unsigned int part, char *buf, size_t len) {
  const unsigned int parts = heishaKnxNamesJsonParts();
  const unsigned int first = part * NAMES_PER_PART;
  size_t used = 0;
  buf[0] = '\0';
  if (part >= parts) {
    return 0;
  }
  // the table and index this part starts with
  uint8_t t = 0;
  unsigned int i = first;
  while (t < sizeof(jsonTables) && i >= heishaKnxTableSize(jsonTables[t])) {
    i -= heishaKnxTableSize(jsonTables[t]);
    t++;
  }
  // A comma goes in front of every name but the first of its list ("values" or "commands"):
  // is there a name of the same list before this part? (Nearly always the very first one.)
  bool firstOfList = true;
  for (uint8_t tt = 0; tt <= t && tt < sizeof(jsonTables) && firstOfList; tt++) {
    if ((jsonTables[tt] < HEISHA_KNX_TABLE_CMD) != (jsonTables[t] < HEISHA_KNX_TABLE_CMD)) {
      continue; // the other list
    }
    const unsigned int end = (tt == t) ? i : heishaKnxTableSize(jsonTables[tt]);
    for (unsigned int ii = 0; ii < end && firstOfList; ii++) {
      firstOfList = !jsonUsable(jsonTables[tt], ii);
    }
  }
  for (unsigned int n = 0; n < NAMES_PER_PART && used < len; n++, i++) {
    while (t < sizeof(jsonTables) && i >= heishaKnxTableSize(jsonTables[t])) {
      i = 0;
      t++;
    }
    if (t >= sizeof(jsonTables)) {
      break;
    }
    const uint8_t table = jsonTables[t];
    if (first + n == 0) {
      used += snprintf_P(buf + used, len - used, PSTR("\"values\":["));
    } else if (table == HEISHA_KNX_TABLE_CMD && i == 0) {
      used += snprintf_P(buf + used, len - used, PSTR("],\"commands\":["));
      firstOfList = true;
    }
    if (jsonUsable(table, i) && used < len) {
      const uint16_t id = HEISHA_KNX_ID(table, i);
      char name[MAX_TOPIC_LEN];
      char dpt[12];
      heishaKnxName(id, name, sizeof(name));
      heishaKnxDptHint(id, dpt, sizeof(dpt));
      used += snprintf_P(buf + used, len - used, PSTR("%s[\"%s\",\"%s\"]"), firstOfList ? "" : ",", name, dpt);
      firstOfList = false;
    }
  }
  if (part == parts - 1 && used < len) {
    used += snprintf_P(buf + used, len - used, PSTR("]"));
  }
  if (used == 0 && len > 1) {
    buf[used++] = ' '; // never hand out an empty part, the web server would end the response
    buf[used] = '\0';
  }
  return used < len ? used : len - 1;
}

static const char *valueHint(const char **description) {
  int modes = atoi(description[0]);
  if (modes == 2) {
    return "1.001"; // two states: switch
  }
  if (modes > 2) {
    return "5.010"; // mode number
  }
  if (description == Celsius) return "9.001";
  if (description == Kelvin) return "9.002";
  if (description == Kilowatt) return "9.024";
  if (description == Watt) return "14.056";
  if (description == Hertz) return "14.033";
  if (description == Ampere) return "14.019";
  if (description == Percent) return "5.001";
  if (description == ErrorState || description == Model) return "16.000";
  if (description == Counter || description == Hours || description == Minutes || description == RotationsPerMin
      || description == Duty || description == Steps || description == ZoneConfiguration) {
    return "12.001"; // whole numbers
  }
  return "14.000"; // any other measurement: 4 byte float
}

static bool endsWith(const char *text, const char *suffix) {
  size_t textLen = strlen(text);
  size_t suffixLen = strlen(suffix);
  return textLen >= suffixLen && strcmp(text + textLen - suffixLen, suffix) == 0;
}

static const char *commandHint(const char *name) {
  if (strstr(name, "Temp") != nullptr || strstr(name, "Delta") != nullptr) {
    return "9.001";
  }
  static const char *const switches[] = { "SetHeatpump", "SetHolidayMode", "SetMainSchedule", "SetAltExternalSensor", "SetBuffer",
                                          "SetReset", "SetBivalentControl", "SetQuietModeSchedule", "SetExternalControl",
                                          "SetExternalError", "SetExternalCompressorControl", "SetExternalHeatCoolControl" };
  for (size_t i = 0; i < sizeof(switches) / sizeof(switches[0]); i++) {
    if (strcmp(name, switches[i]) == 0) {
      return "1.001";
    }
  }
  if (strncmp(name, "SetForce", 8) == 0 || endsWith(name, "State")) {
    return "1.001";
  }
  return "5.010";
}

void heishaKnxDptHint(uint16_t id, char *buf, size_t len) {
  uint8_t table = HEISHA_KNX_ID_TABLE(id);
  uint8_t index = HEISHA_KNX_ID_INDEX(id);
  const char *hint = "5.010";
  if (index < heishaKnxTableSize(table)) {
    switch (table) {
      case HEISHA_KNX_TABLE_TOP:
        hint = valueHint(topicDescription[index]);
        break;
      case HEISHA_KNX_TABLE_XTOP:
        hint = valueHint(xtopicDescription[index]);
        break;
      case HEISHA_KNX_TABLE_OPT:
        hint = valueHint(opttopicDescription[index]);
        break;
      case HEISHA_KNX_TABLE_RULE:
        hint = "1.001"; // a rule is typically started by a push button
        break;
      default: {
          char name[32];
          if (heishaKnxName(id, name, sizeof(name))) {
            hint = commandHint(name);
          }
        }
        break;
    }
  }
  snprintf(buf, len, "%s", hint);
}

#endif // USE_KNX
