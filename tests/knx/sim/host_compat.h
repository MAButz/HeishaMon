// Force-included (-include) into every file of the host build.
// The thelsing/knx stack takes htons()/ntohs() from <arpa/inet.h> on Linux only;
// give other hosts (MinGW) the same functions.
#pragma once

#if defined(__cplusplus) && !defined(__linux__)
#include <cstdint>

static inline uint16_t htons(uint16_t x) { return (uint16_t)((x << 8) | (x >> 8)); }
static inline uint16_t ntohs(uint16_t x) { return htons(x); }
static inline uint32_t htonl(uint32_t x) {
  return ((x & 0x000000FFu) << 24) | ((x & 0x0000FF00u) << 8) | ((x & 0x00FF0000u) >> 8) | ((x & 0xFF000000u) >> 24);
}
static inline uint32_t ntohl(uint32_t x) { return htonl(x); }
#endif

#if defined(__cplusplus) && defined(_WIN32)
#include <ctime>

static inline struct tm *gmtime_r(const time_t *time, struct tm *result) { return gmtime_s(result, time) == 0 ? result : nullptr; }
static inline struct tm *localtime_r(const time_t *time, struct tm *result) { return localtime_s(result, time) == 0 ? result : nullptr; }
#endif
