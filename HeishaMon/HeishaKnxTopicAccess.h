// Implementation of the topic part of HeishaKnxTables.h. Included by decode.cpp (and by the
// host tests), not a header for general use: it defines functions.

#include "HeishaKnx.h"
#include "HeishaKnxTables.h"

static const char *heishaKnxValueHint(const char **description) {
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

unsigned int heishaKnxTopicCount(uint8_t table) {
  switch (table) {
    case HEISHA_KNX_TABLE_TOP:
      return NUMBER_OF_TOPICS;
    case HEISHA_KNX_TABLE_XTOP:
      return NUMBER_OF_TOPICS_EXTRA;
    case HEISHA_KNX_TABLE_OPT:
      return NUMBER_OF_OPT_TOPICS;
  }
  return 0;
}

const char *heishaKnxTopicName(uint8_t table, unsigned int index) {
  if (index >= heishaKnxTopicCount(table)) {
    return nullptr;
  }
  switch (table) {
    case HEISHA_KNX_TABLE_TOP:
      return topics[index];
    case HEISHA_KNX_TABLE_XTOP:
      return xtopics[index];
    default:
      return optTopics[index];
  }
}

const char *heishaKnxTopicDpt(uint8_t table, unsigned int index) {
  if (index >= heishaKnxTopicCount(table)) {
    return "5.010";
  }
  switch (table) {
    case HEISHA_KNX_TABLE_TOP:
      return heishaKnxValueHint(topicDescription[index]);
    case HEISHA_KNX_TABLE_XTOP:
      return heishaKnxValueHint(xtopicDescription[index]);
    default:
      return heishaKnxValueHint(opttopicDescription[index]);
  }
}
