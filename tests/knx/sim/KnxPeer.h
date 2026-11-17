// The "other KNX devices" of the simulation: builds and takes apart KNXnet/IP
// routing telegrams by hand. It deliberately shares no code with the thelsing
// stack, so the tests check the stack's telegrams against the KNX specification
// and not against the stack itself.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

struct KnxTelegram {
  enum Service { Read, Response, Write, Other };
  bool valid = false;         // a KNXnet/IP routing indication with a group telegram inside
  uint16_t source = 0;        // individual address of the sender
  uint16_t destination = 0;   // group address
  Service service = Other;
  bool shortData = false;     // value of up to 6 bits, carried inside the APCI byte
  std::vector<uint8_t> data;  // the value (one byte for shortData)
};

namespace knxpeer {

inline std::vector<uint8_t> routingIndication(uint16_t source, uint16_t ga, KnxTelegram::Service service,
                                              const std::vector<uint8_t> &data, bool shortData) {
  uint8_t apci = (service == KnxTelegram::Write) ? 0x80 : (service == KnxTelegram::Response) ? 0x40 : 0x00;
  std::vector<uint8_t> cemi = {
    0x29,       // L_Data.ind
    0x00,       // no additional info
    0xBC,       // standard frame, no repeat, broadcast, priority low
    0xE0,       // group address, hop count 6
    (uint8_t)(source >> 8), (uint8_t)source,
    (uint8_t)(ga >> 8), (uint8_t)ga,
  };
  if (service == KnxTelegram::Read) {
    cemi.insert(cemi.end(), { 0x01, 0x00, 0x00 });
  } else if (shortData) {
    cemi.insert(cemi.end(), { 0x01, 0x00, (uint8_t)(apci | (data.at(0) & 0x3F)) });
  } else {
    cemi.push_back((uint8_t)(1 + data.size()));
    cemi.push_back(0x00);
    cemi.push_back(apci);
    cemi.insert(cemi.end(), data.begin(), data.end());
  }
  uint16_t total = (uint16_t)(6 + cemi.size());
  std::vector<uint8_t> frame = { 0x06, 0x10, 0x05, 0x30, (uint8_t)(total >> 8), (uint8_t)total };
  frame.insert(frame.end(), cemi.begin(), cemi.end());
  return frame;
}

inline KnxTelegram parse(const std::vector<uint8_t> &f) {
  KnxTelegram t;
  if (f.size() < 17 || f[0] != 0x06 || f[1] != 0x10 || f[2] != 0x05 || f[3] != 0x30) {
    return t; // not a routing indication
  }
  if ((size_t)((f[4] << 8) | f[5]) != f.size() || f[6] != 0x29) {
    return t;
  }
  size_t c = 8 + f[7]; // skip additional info
  if (f.size() < c + 9 || (f[c + 1] & 0x80) == 0) {
    return t; // not addressed to a group
  }
  t.source = (uint16_t)((f[c + 2] << 8) | f[c + 3]);
  t.destination = (uint16_t)((f[c + 4] << 8) | f[c + 5]);
  uint8_t length = f[c + 6];
  if (length < 1 || f.size() != c + 8 + length) {
    return t;
  }
  uint16_t apci = (uint16_t)(((f[c + 7] & 0x03) << 8) | f[c + 8]);
  switch (apci & 0x3C0) {
    case 0x000: t.service = KnxTelegram::Read; break;
    case 0x040: t.service = KnxTelegram::Response; break;
    case 0x080: t.service = KnxTelegram::Write; break;
    default: t.service = KnxTelegram::Other; break;
  }
  if (length == 1) {
    t.shortData = true;
    t.data.push_back((uint8_t)(apci & 0x3F));
  } else {
    t.data.assign(f.begin() + c + 9, f.end());
  }
  t.valid = (f[c + 7] & 0xFC) == 0; // unnumbered data
  return t;
}

// ---- datapoint types, written from the KNX specification -----------------------

inline std::vector<uint8_t> dpt9(double value) { // 2 byte float: 0.01 * mantissa * 2^exponent
  long mantissa = std::lround(value * 100.0);
  int exponent = 0;
  while (mantissa > 2047 || mantissa < -2048) {
    mantissa = (long)std::lround(mantissa / 2.0);
    exponent++;
  }
  uint16_t raw = (uint16_t)(((mantissa < 0) ? 0x8000 : 0) | (exponent << 11) | (mantissa & 0x7FF));
  return { (uint8_t)(raw >> 8), (uint8_t)raw };
}

inline double dpt9Value(const std::vector<uint8_t> &data) {
  uint16_t raw = (uint16_t)((data.at(0) << 8) | data.at(1));
  int mantissa = raw & 0x7FF;
  if (raw & 0x8000) {
    mantissa -= 2048;
  }
  return 0.01 * mantissa * (double)(1 << ((raw >> 11) & 0x0F));
}

inline std::vector<uint8_t> dpt14(float value) { // IEEE 754 single, big endian
  uint32_t raw;
  static_assert(sizeof(raw) == sizeof(value), "float must be 32 bit");
  memcpy(&raw, &value, sizeof(raw));
  return { (uint8_t)(raw >> 24), (uint8_t)(raw >> 16), (uint8_t)(raw >> 8), (uint8_t)raw };
}

// Value of a datapoint as it travels on the bus. Sets shortData for values of up
// to 6 bits. Returns an empty vector for a datapoint type the peer does not know.
inline std::vector<uint8_t> encode(int main, int sub, const std::string &value, bool *shortData) {
  *shortData = false;
  if (main == 16) {
    std::vector<uint8_t> data(14, 0);
    memcpy(data.data(), value.data(), value.size() < 14 ? value.size() : 14);
    return data;
  }
  double number = atof(value.c_str());
  long whole = std::lround(number);
  switch (main) {
    case 1:
      *shortData = true;
      return { (uint8_t)(number != 0 ? 1 : 0) };
    case 5:
      if (sub == 1) {
        whole = std::lround(number * 255.0 / 100.0); // percent
      } else if (sub == 3) {
        whole = std::lround(number * 255.0 / 360.0); // angle
      }
      return { (uint8_t)whole };
    case 6:
    case 17:
    case 18:
    case 20:
      return { (uint8_t)whole };
    case 7:
    case 8:
      return { (uint8_t)(whole >> 8), (uint8_t)whole };
    case 9:
      return dpt9(number);
    case 12:
    case 13:
      return { (uint8_t)(whole >> 24), (uint8_t)(whole >> 16), (uint8_t)(whole >> 8), (uint8_t)whole };
    case 14:
      return dpt14((float)number);
  }
  return {};
}

// The value of a telegram as a number (or text for strings), for display and comparison.
inline std::string decode(int main, int sub, const std::vector<uint8_t> &d) {
  char buf[32];
  auto size = d.size();
  double number = 0;
  if (main == 16) {
    std::string text(d.begin(), d.end());
    return text.substr(0, text.find('\0'));
  }
  if ((main == 1 || main == 5 || main == 6 || main == 17 || main == 18 || main == 20) && size == 1) {
    number = (main == 6) ? (double)(int8_t)d[0] : (double)d[0];
    if (main == 5 && sub == 1) {
      number = std::round(number * 100.0 / 255.0);
    } else if (main == 5 && sub == 3) {
      number = std::round(number * 360.0 / 255.0);
    }
  } else if ((main == 7 || main == 8) && size == 2) {
    uint16_t raw = (uint16_t)((d[0] << 8) | d[1]);
    number = (main == 8) ? (double)(int16_t)raw : (double)raw;
  } else if (main == 9 && size == 2) {
    number = dpt9Value(d);
  } else if ((main == 12 || main == 13) && size == 4) {
    uint32_t raw = ((uint32_t)d[0] << 24) | ((uint32_t)d[1] << 16) | ((uint32_t)d[2] << 8) | d[3];
    number = (main == 13) ? (double)(int32_t)raw : (double)raw;
  } else if (main == 14 && size == 4) {
    uint32_t raw = ((uint32_t)d[0] << 24) | ((uint32_t)d[1] << 16) | ((uint32_t)d[2] << 8) | d[3];
    float value;
    memcpy(&value, &raw, sizeof(value));
    number = value;
  } else {
    return "?";
  }
  snprintf(buf, sizeof(buf), "%.2f", number);
  std::string text = buf;
  while (text.back() == '0') {
    text.pop_back(); // 35.50 -> 35.5, 4.00 -> 4
  }
  if (text.back() == '.') {
    text.pop_back();
  }
  return text;
}

inline std::string groupAddress(uint16_t ga) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%u/%u/%u", ga >> 11, (ga >> 8) & 7, ga & 0xFF);
  return buf;
}

inline std::string individualAddress(uint16_t pa) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%u.%u.%u", pa >> 12, (pa >> 8) & 15, pa & 0xFF);
  return buf;
}

inline std::string hex(const std::vector<uint8_t> &data) {
  std::string text;
  char buf[4];
  for (uint8_t b : data) {
    snprintf(buf, sizeof(buf), "%02X ", b);
    text += buf;
  }
  if (!text.empty()) {
    text.pop_back();
  }
  return text;
}

} // namespace knxpeer
