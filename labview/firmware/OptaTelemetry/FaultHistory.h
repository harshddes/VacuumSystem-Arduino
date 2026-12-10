#pragma once
#include <stdint.h>

namespace maize {
constexpr unsigned faultHistoryCapacity=5;
struct FaultEvent {
  uint32_t timestamp=0, cause=0, request=0, tripped=0, hornet=0;
};

struct FaultHistory {
  // Newest first. Only error events consume entries, never repeated scans of a latched fault.
  FaultEvent entries[faultHistoryCapacity]={};
  uint32_t recorded=0, observedLatch=0, observedHornet=0;

  bool observe(uint32_t timestamp,uint32_t latch,uint32_t rejected,uint32_t request,uint32_t hornet=0) {
    const auto newLatch=latch&~observedLatch;
    const auto newHornet=hornet&~observedHornet;
    observedLatch=latch;
    observedHornet=hornet;
    if (!(newLatch|rejected|newHornet)) return false;
    for (unsigned i=faultHistoryCapacity-1;i>0;--i) entries[i]=entries[i-1];
    entries[0]={timestamp,newLatch|rejected,request,newLatch,newHornet};
    if (recorded<faultHistoryCapacity) ++recorded;
    return true;
  }
};

}
