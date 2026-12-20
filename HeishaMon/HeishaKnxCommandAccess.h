// Implementation of the command part of HeishaKnxTables.h. Included by commands.cpp (and by the
// host tests), not a header for general use: it defines functions.

#include "HeishaKnxTables.h"

unsigned int heishaKnxCommandCount(bool optional) {
  return optional ? sizeof(optionalCommands) / sizeof(optionalCommands[0]) : sizeof(commands) / sizeof(commands[0]);
}

bool heishaKnxCommandName(bool optional, unsigned int index, char *buf, size_t len) {
  if (len == 0 || index >= heishaKnxCommandCount(optional)) {
    return false;
  }
  if (optional) {
    optCmdStruct tmp;
    memcpy_P(&tmp, &optionalCommands[index], sizeof(tmp));
    strncpy(buf, tmp.name, len - 1);
  } else {
    cmdStruct tmp;
    memcpy_P(&tmp, &commands[index], sizeof(tmp));
    strncpy(buf, tmp.name, len - 1);
  }
  buf[len - 1] = '\0';
  return true;
}
