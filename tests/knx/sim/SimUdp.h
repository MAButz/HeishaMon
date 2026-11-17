#pragma once

#include <cstddef>
#include <cstdint>

// Addresses and ports are in host byte order. A handle below 0 means failure.
long long simUdpJoin(uint32_t multicastAddress, uint16_t port);
void simUdpClose(long long handle);
void simUdpSend(long long handle, uint32_t address, uint16_t port, const uint8_t *data, size_t length);
int simUdpReceive(long long handle, uint8_t *data, size_t maxLength, uint32_t *address, uint16_t *port);
