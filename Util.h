#pragma once

#include <chrono>
#include <cstdint>
#include <string>

namespace util {

std::string trim(const std::string& s);
std::string toLower(std::string s);

// Strict unsigned-integer parse: digits only, no sign, no trailing garbage.
bool parseU64(const std::string& s, uint64_t& out);

// Parses a hexadecimal literal with an optional 0x/0X prefix.
bool parseHexU64(const std::string& s, uint64_t& out);

bool isPowerOfTwo(uint64_t v);

// [A-Za-z_][A-Za-z0-9_]*
bool isIdentifier(const std::string& s);

// Non-empty string containing decimal digits only.
bool isDecimalLiteral(const std::string& s);

uint16_t clampU16(uint64_t v);
uint8_t  clampU8(uint64_t v);

// MM/DD/YYYY HH:MM:SSAM (12-hour clock, no space before AM/PM).
std::string formatTimestamp(std::chrono::system_clock::time_point tp);

// HH:MM:SS (24-hour clock), used by memory-violation messages.
std::string formatClock(std::chrono::system_clock::time_point tp);

// Lowercase hexadecimal with a 0x prefix.
std::string toHex(uint64_t v);

uint64_t envU64(const char* name, uint64_t fallback);

} // namespace util
