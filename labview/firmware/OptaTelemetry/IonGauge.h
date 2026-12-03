#pragma once
#include <stdint.h>

namespace maize {
enum IgFeedback { IgUnknown, IgProvenOff, IgProvenOn };
enum IgState { IgUnavailable, IgOff, IgStarting, IgOn, IgPressureBlocked, IgInterlockBlocked,
               IgStartFailed, IgOffSelected, IgFeedbackLost, IgStopping };

struct IonGauge {
  bool command=false, autoAttempted=false, provedOn=false;
  unsigned notice=IgOff;
  uint32_t startTime=0;

  void tick(uint32_t now, bool ready, bool permitted, bool automatic, bool pressed,
            bool entryPressure, bool holdPressure, IgFeedback feedback, uint32_t startTimeoutMs) {
    if (!automatic) autoAttempted=false;
    if (!ready || !permitted || (command && !holdPressure)) {
      if (command || pressed) {
        autoAttempted=automatic;
        notice=permitted && ready ? IgPressureBlocked : IgInterlockBlocked;
      }
      command=provedOn=false;
      return;
    }
    if (pressed && (command || feedback==IgProvenOn)) {
      command=provedOn=false;
      autoAttempted=automatic;
      notice=IgOffSelected;
      return;
    }
    if (command) {
      if (feedback==IgProvenOn) provedOn=true;
      else if (provedOn || now-startTime>=startTimeoutMs) {
        notice=provedOn ? IgFeedbackLost : IgStartFailed;
        command=provedOn=false;
        autoAttempted=automatic;
      }
      return;
    }
    if (pressed && (!entryPressure || feedback!=IgProvenOff)) {
      notice=feedback==IgUnknown ? IgFeedbackLost : IgPressureBlocked;
      return;
    }
    if (entryPressure && feedback==IgProvenOff && (pressed || (automatic && !autoAttempted))) {
      command=true;
      startTime=now;
      autoAttempted=automatic;
      notice=IgOff;
    }
  }

  unsigned state(IgFeedback feedback) const {
    if (command) return feedback==IgProvenOn ? IgOn : IgStarting;
    if (feedback==IgProvenOn) return IgStopping;
    if (feedback==IgUnknown && notice==IgOff) return IgUnavailable;
    return notice;
  }
};
}
