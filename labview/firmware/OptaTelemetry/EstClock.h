#pragma once
#include <stdint.h>

namespace maize {
constexpr uint32_t earliestUtc=1704067200UL, latestUtc=2147483647UL;
constexpr uint32_t estOffset=5*60*60, secondsPerDay=24*60*60, cryoCutoffEst=21*60*60;
inline bool validUtc(int64_t utc) { return utc>=earliestUtc && utc<=latestUtc; }
inline uint32_t estDay(uint32_t utc) { return (utc-estOffset)/secondsPerDay; }
inline uint32_t estSecondOfDay(uint32_t utc) { return (utc-estOffset)%secondsPerDay; }
}
