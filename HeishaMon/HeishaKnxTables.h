// Access to the value and command tables of decode.h and commands.h for the KNX names.
//
// Those tables are static in their headers, so every source file that includes the headers
// carries its own copy (12 kB of flash for HeishaKnxNames.cpp alone). These functions are
// compiled into decode.cpp and commands.cpp, which have the tables anyway.

#ifndef HEISHA_KNX_TABLES_H
#define HEISHA_KNX_TABLES_H

#include <stddef.h>
#include <stdint.h>

// table: HEISHA_KNX_TABLE_TOP, _XTOP or _OPT
unsigned int heishaKnxTopicCount(uint8_t table);
const char *heishaKnxTopicName(uint8_t table, unsigned int index); // in flash (PROGMEM); nullptr if there is none
const char *heishaKnxTopicDpt(uint8_t table, unsigned int index);  // datapoint type that fits the unit of the value

unsigned int heishaKnxCommandCount(bool optional);
bool heishaKnxCommandName(bool optional, unsigned int index, char *buf, size_t len);

#endif
