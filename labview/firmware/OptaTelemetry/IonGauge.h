#pragma once
#include <stdint.h>

namespace maize {
enum IgFeedback { IgUnknown, IgProvenOff, IgProvenOn };
enum IgState { IgUnavailable, IgOff, IgStarting, IgOn, IgPressureBlocked, IgInterlockBlocked,
               IgStartFailed, IgOffSelected, IgFeedbackLost, IgStopping, IgGaugeFault };

struct IgPermits {
  bool independent, armed, automatic, entryPressure, holdPressure, pressureKnown;
  bool statusHealthy, reportedFault;
};

struct IonGauge {
  bool command=false, autoAttempted=false, provedOn=false;
  unsigned notice=IgOff;
  uint32_t startTime=0;
  bool manualOff=false, retryRequired=false, belowEntry=false;
  uint32_t belowEntrySince=0;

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

  void tickPanel(uint32_t now,const IgPermits& p,bool pressed,IgFeedback feedback,
                 uint32_t dwellMs,uint32_t startTimeoutMs) {
    const bool low=p.independent && p.armed && p.statusHealthy && p.entryPressure;
    if (low && !belowEntry) belowEntrySince=now;
    belowEntry=low;
    const bool canStart=low && now-belowEntrySince>=dwellMs && feedback==IgProvenOff;
    const bool switchedOff=pressed && (command || feedback==IgProvenOn);
    if (switchedOff) {
      manualOff=true;
      notice=IgOffSelected;
      command=provedOn=false;
    }
    if (p.reportedFault || (command && (!p.statusHealthy || !p.pressureKnown || feedback==IgUnknown))) {
      retryRequired=true;
      notice=p.reportedFault?IgGaugeFault:IgFeedbackLost;
      command=provedOn=false;
      return;
    }
    if (switchedOff) return;
    const bool canHold=p.independent && (p.armed || provedOn || feedback==IgProvenOn);
    if (command && (!canHold || !p.holdPressure)) {
      notice=canHold?IgPressureBlocked:IgInterlockBlocked;
      command=provedOn=false;
      return;
    }
    if (command) {
      if (feedback==IgProvenOn) provedOn=true;
      else if (provedOn || now-startTime>=startTimeoutMs) {
        notice=provedOn?IgFeedbackLost:IgStartFailed;
        retryRequired=true;
        command=provedOn=false;
      }
      return;
    }
    if (pressed && !canStart) {
      notice=!p.independent || !p.armed?IgInterlockBlocked:!p.statusHealthy || feedback==IgUnknown?
        IgFeedbackLost:IgPressureBlocked;
      return;
    }
    if (canStart && (pressed || (p.automatic && !manualOff && !retryRequired))) {
      manualOff=retryRequired=false;
      command=true;
      startTime=now;
      notice=IgOff;
    } else if (manualOff && !retryRequired && !pressed && notice==IgPressureBlocked && p.entryPressure) {
      notice=IgOffSelected;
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
