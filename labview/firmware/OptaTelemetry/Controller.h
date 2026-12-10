#pragma once
#include <stdint.h>
#include "EstClock.h"

namespace maize {
namespace cfg = installation;
enum Valve { Rough=1, Vent=2, Turbo=4, Cryo=8 };
enum Mode { Off, Manual, Auto, Invalid };
enum PanelMode { NormalOperation, MaintenanceOperation, PanelModeUnavailable=3 };
enum Stage { Disarmed, Armed, Roughing, Isolating, HighVacuum, VentPreparation, Venting, VentClosing, Fault, Stopped,
             TurboIsolation, CryoHighVacuum, TurboHold };
enum PumpdownBlock { ReadyToStart, ArmFirst, CloseValvesFirst, NeedPressure, NeedRoughingPermit, NeedTurboPermit };
enum CryoHold { CryoAvailable, CryoClockHold, CryoScheduledHold };
constexpr uint8_t pumpValves=Rough|Turbo|Cryo;
constexpr uint32_t ventHoldMs=5000;
constexpr uint8_t pumpdownRequest=1u<<4; // Fault-history request bit, separate from valve bits.
enum LetUpAction { NoLetUpAction, OpenLetUp, GuardedVent };
struct LetUpSwitch {
  enum Phase { WaitForRelease, Neutral, Timing, Consumed };
  Phase phase=WaitForRelease;
  uint32_t since=0;

  LetUpAction update(uint32_t now,bool down,bool available,bool maintenance) {
    if (!available) {
      phase=WaitForRelease;
      return NoLetUpAction;
    }
    if (!down) {
      const bool wasTiming=phase==Timing;
      phase=Neutral;
      if (wasTiming) return now-since>=ventHoldMs?GuardedVent:OpenLetUp;
    } else if (phase==Neutral) {
      since=now;
      phase=maintenance?Timing:Consumed;
      if (!maintenance) return GuardedVent;
    } else if (phase==Timing && now-since>=ventHoldMs) {
      phase=Consumed;
      return GuardedVent;
    }
    return NoLetUpAction;
  }
};
struct PumpdownProfile {
  float turboCrossoverTorr;
  uint32_t utc;
  uint32_t modeIsolationMs=0;
};
struct Snapshot {
  uint32_t time=0, positions=0, basic=0;
  uint8_t selectors=0;
  Mode mode=Invalid;
  bool arm=false, pump=false, vent=false, validPanel=false;
  bool roughClosure=false, ventClosure=false, processSafe=false;
  bool pressureValid=false;
  float torr=0;
  bool stopRequested=false; // A confirmed operator request, separate from the NC circuit permissive.
  uint8_t pumpOpen=0, pumpClose=0; // Debounced momentary requests for the spring-return panel.
  bool panelNeutral=true;
  PanelMode panelMode=NormalOperation;
  bool letUpOpen=false;
  uint32_t inputTime=0;
};
struct Decision {
  uint32_t attempt=0, status=0, site=0, events=0, alarms=0;
  uint32_t rejected=0;
  uint8_t operatorRequest=0;
  bool modeIsolation=false, igOffRequested=false;
};
inline uint32_t evaluate(uint32_t attempt,uint32_t pos,uint32_t status,uint32_t site,uint32_t events) {
  uint32_t alarms;
  #include "PermissionRules.h"
  return alarms;
}
struct Controller {
  Stage stage=Disarmed;
  PumpdownBlock pumpdownBlock=ReadyToStart;
  Mode previousMode=Invalid;
  PanelMode previousPanelMode=NormalOperation;
  bool modePrimed=false, isolationPending=false;
  uint32_t isolationSince=0;
  bool operatorStopped=false, manualVentPending=false;
  uint32_t manualVentSince=0;
  LetUpSwitch letUp;
  bool silenced=false, primed=false, oldArm=false, oldPump=false, oldVent=false, motion[2]={};
  uint8_t command=0;
  uint32_t latch=0, stageSince=0, motionSince[2]={}, belowSince[2]={};
  bool below[2]={}, qualifiedBelow[2]={};
  unsigned overrideOpen=0, overrideClose=0;
  unsigned cryoHold=CryoAvailable;
  bool clockWasUnavailable=false;
  uint32_t lastCryoCutoffDay=0, lastRefusal=0;
  Decision d;
  bool highVacuumSequence() const {
    return stage==HighVacuum || stage==TurboIsolation || stage==CryoHighVacuum || stage==TurboHold;
  }
  bool ventSequence() const { return stage>=VentPreparation && stage<=VentClosing; }
  bool sequenceActive() const { return stage==Roughing || stage==Isolating || highVacuumSequence() || ventSequence(); }
  bool armed() const { return stage==Armed || sequenceActive(); }
  void enter(Stage next,uint32_t now) {
    if (stage==next) return;
    stage=next;
    stageSince=now;
  }
  void updatePressure(const Snapshot& s,unsigned index,float enter,float trip,uint32_t permission,uint8_t valve,bool inclusive) {
    bool low=s.pressureValid && enter>0 && (s.torr<enter || (inclusive && s.torr==enter));
    if(low && !below[index]) belowSince[index]=s.time;
    if(!low) qualifiedBelow[index]=false;
    else if(uint32_t(s.time-belowSince[index])>=cfg::pressureDwellMs) qualifiedBelow[index]=true;
    below[index]=low;
    // An authorized opening uses entry dwell; a continuing opening uses trip hysteresis.
    if ((command & valve) ? s.pressureValid && (s.torr<trip || (inclusive && s.torr==trip)) :
        qualifiedBelow[index]) d.status |= permission;
  }
  void supervise(const Snapshot& s,unsigned i,uint8_t valve,unsigned shift) {
    unsigned p=(s.positions>>shift)&3;
    unsigned expected=(command & valve)?2:1;
    uint32_t limit=(command & valve)?cfg::travelOpenMs:cfg::travelCloseMs;
    if(p==expected) motion[i]=false;
    if(motion[i]) {
      if(limit && uint32_t(s.time-motionSince[i])<limit) d.events |= i==0?1:2;
      else { d.events |= 16; motion[i]=false; }
    } else if(p!=expected && p!=3) d.events |= 64;
  }
  uint32_t unsensedCloseSince[2]={};
  bool settling[2]={};
  bool closedOutput(unsigned index,uint32_t now) {
    if(settling[index] && uint32_t(now-unsensedCloseSince[index])>=cfg::travelCloseMs) settling[index]=false;
    return !(command&(1u<<index)) && !settling[index];
  }
  void setCommand(uint8_t next,uint32_t now) {
    for(unsigned i=0;i<2;i++) if((command & ~next) & (1u<<i)) {
      unsensedCloseSince[i]=now; settling[i]=true;
    }
    for(unsigned i=0;i<2;i++) if ((next^command)&(i==0?Cryo:Turbo)) {
      motion[i]=true; motionSince[i]=now;
    }
    command=next;
  }
  void trip(uint32_t alarms,uint32_t now,bool springReturn) {
    latch|=alarms;
    manualVentPending=false;
    letUp.phase=LetUpSwitch::WaitForRelease;
    enter(springReturn?Disarmed:Fault,now);
  }
  bool pumpPathsAllowed(uint8_t requested,const Snapshot& s,bool roughClosed,const PumpdownProfile* profile) const {
    // Count outputs, gate travel and the roughing close interval until closure is proven.
    unsigned paths=((requested | command)&pumpValves) | (roughClosed?0:Rough)
      | ((s.positions&48)==16?0:Turbo) | ((s.positions&192)==64?0:Cryo);
    if (profile && (paths&Rough) && (paths&(Turbo|Cryo))) return false;
    return paths==0 || (cfg::allowedPumpMasks & (1u<<paths));
  }

  void advancePumpdown(const Snapshot& s,const PumpdownProfile& profile,bool roughClosed) {
    const bool turboOpen=command&Turbo && (s.positions&48)==32;
    const bool turboPermit=(d.status&(512|1024|8192))==(512|1024|8192);
    const bool cryoPermit=(d.status&(256|4096))==(256|4096);
    const auto elapsed=s.time-stageSince;
    switch (stage) {
      case Roughing:
        if (!s.pressureValid || elapsed>=cfg::roughdownMs) d.events|=32;
        else if (turboPermit && s.torr<=profile.turboCrossoverTorr) enter(Isolating,s.time);
        break;
      case Isolating:
        if (!s.pressureValid || elapsed>=cfg::roughdownMs) d.events|=32;
        else if (roughClosed && turboPermit && s.torr<=profile.turboCrossoverTorr) enter(HighVacuum,s.time);
        else if (!roughClosed && elapsed>cfg::travelCloseMs) d.events|=16;
        break;
      case HighVacuum:
        if (turboOpen && (cryoHold || (overrideClose&Cryo))) enter(TurboHold,s.time);
        else if (turboOpen && cryoPermit && roughClosed &&
                 pumpPathsAllowed(Turbo|Cryo,s,roughClosed,&profile)) enter(CryoHighVacuum,s.time);
        else if (elapsed>=cfg::turboToCryoMs) d.events|=32;
        break;
      case CryoHighVacuum:
        if (cryoHold && !(overrideOpen&Cryo)) enter(TurboHold,s.time);
        break;
      default: break;
    }
  }

  void tick(const Snapshot& s,bool released,bool allowVentFromManual=false,const PumpdownProfile* profile=nullptr) {
    const Stage previousStage=stage;
    const bool wasArmed=armed();
    d=Decision();
    d.status=s.basic;
    if (!primed && s.validPanel) {
      for (unsigned i=0; i<2; ++i) {
        unsensedCloseSince[i]=s.time;
        settling[i]=true;
      }
    }
    const bool roughClosed=primed && s.roughClosure;
    const bool ventClosed=primed && s.ventClosure;
    const bool allClosed=roughClosed && ventClosed && s.positions==85;
    d.site=(released?1:0)|(ventClosed?2:0)|(roughClosed?4:0)|(s.processSafe?16:0);
    const bool maintenance=profile && s.panelMode==MaintenanceOperation;
    const bool panelModeValid=!profile || s.panelMode!=PanelModeUnavailable;
    if (profile && ((!modePrimed && s.validPanel) || (modePrimed && s.panelMode!=previousPanelMode))) {
      modePrimed=true;
      isolationPending=true;
      isolationSince=s.time;
      setCommand(0,s.time);
      enter(Disarmed,s.time);
      overrideOpen=overrideClose=0;
      pumpdownBlock=ReadyToStart;
      manualVentPending=operatorStopped=false;
      lastRefusal=0;
    }
    d.modeIsolation=isolationPending || !panelModeValid;
    if (isolationPending && allClosed && (s.basic&64) && panelModeValid) isolationPending=false;
    if (isolationPending && released && profile->modeIsolationMs &&
        (!allClosed || !(s.basic&64)) && s.time-isolationSince>=profile->modeIsolationMs) {
      d.events|=16;
      trip(1UL<<25,s.time,true);
    }
    if(s.pressureValid) d.status|=2048;
    constexpr uint32_t cryoPressurePermit=4096, turboPressurePermit=8192;
    constexpr uint32_t cryoReady=256, turboReady=512|1024;
    updatePressure(s,0,cfg::cryoEnterTorr,cfg::cryoTripTorr,cryoPressurePermit,Cryo,profile!=nullptr);
    updatePressure(s,1,cfg::turboEnterTorr,cfg::turboTripTorr,turboPressurePermit,Turbo,profile!=nullptr);
    bool modeChange=s.mode!=previousMode;
    bool edgeAllowed=primed && !modeChange && s.validPanel && !d.modeIsolation;
    bool armEdge=edgeAllowed && s.arm && !oldArm;
    const uint8_t closeRequests=edgeAllowed?s.pumpClose:0;
    const bool stop=s.stopRequested || (profile && !maintenance && (closeRequests&Vent) && ventSequence());
    const auto letUpAction=profile ? letUp.update(s.inputTime,s.letUpOpen,
      edgeAllowed && (s.basic&1) && !stop && !(closeRequests&Vent),maintenance) : NoLetUpAction;
    const bool pumpEdge=edgeAllowed && s.pump && !oldPump;
    const bool ventEdge=edgeAllowed && (profile ? letUpAction==GuardedVent && !ventSequence() : s.vent && !oldVent);
    const uint8_t openRequests=edgeAllowed?(s.pumpOpen&pumpValves)|(letUpAction==OpenLetUp?Vent:0):0;
    d.operatorRequest=s.selectors|openRequests|(ventEdge?Vent:0)|(pumpEdge?pumpdownRequest:0);
    const bool neutral=s.panelNeutral && !s.letUpOpen && !s.selectors && !s.pump && !s.vent &&
      !s.pumpOpen && !s.pumpClose && !openRequests && !ventEdge;
    if (!primed || modeChange || s.mode==Off) {
      if (stage!=Stopped) enter(!profile && latch?Fault:Disarmed,s.time);
      pumpdownBlock=ReadyToStart;
    }
    if (stop) {
      enter(profile?Disarmed:latch?Fault:Stopped,s.time);
      setCommand(0,s.time);
      operatorStopped=profile!=nullptr;
      manualVentPending=false;
      pumpdownBlock=ReadyToStart;
    }
    if (s.mode==Invalid || !panelModeValid) d.status|=32;
    const bool autoOwnsRequests=s.mode==Auto || sequenceActive();
    const bool ventFromManual=allowVentFromManual && s.mode==Manual;
    const bool ventAllowed=autoOwnsRequests || ventFromManual;
    if (!stop) {
      if ((autoOwnsRequests || (ventFromManual && ventEdge)) && s.selectors) d.events|=4;
      if ((!profile && s.pump && s.vent) || (ventEdge && !ventAllowed)) d.events|=8;
      if ((s.selectors || s.pump || s.vent) && !armed()) d.events|=256;
      if (!cfg::autoPathQualified && stage!=Fault &&
          ((ventAllowed && (s.vent || ventEdge || sequenceActive())) ||
           (s.pump && (s.mode==Manual || s.mode==Auto)))) d.events|=128;
    }
    supervise(s,0,Cryo,6); supervise(s,1,Turbo,4);
    const bool ventTakingPriority=profile && (ventEdge || ventSequence());
    if (pumpEdge && ventTakingPriority && !stop) d.rejected|=1UL<<(armed()?14:30);
    if (profile && !armed() && ventEdge && !stop) d.rejected|=1UL<<30;
    const bool manualRequest=maintenance && (openRequests || closeRequests);
    if (pumpEdge && !manualRequest && !stop && !ventTakingPriority && (!profile || !sequenceActive())) {
      pumpdownBlock=ReadyToStart;
      if (!(d.events&(4|8|128))) {
        if (!armed()) pumpdownBlock=ArmFirst;
        else if (stage!=Armed) d.events|=8;
        else if (s.selectors || command || !allClosed || manualVentPending) pumpdownBlock=CloseValvesFirst;
        else if (!s.pressureValid) pumpdownBlock=NeedPressure;
        else if (profile && s.torr<=profile->turboCrossoverTorr) {
          if (!released || (d.status&turboReady)!=turboReady) pumpdownBlock=NeedTurboPermit;
          else enter(Isolating,s.time);
        } else if (!(s.basic&128) || !released) pumpdownBlock=NeedRoughingPermit;
        else enter(Roughing,s.time);
        if (sequenceActive()) {
          overrideOpen=overrideClose=0;
          cryoHold=CryoAvailable;
          clockWasUnavailable=false;
          lastCryoCutoffDay=0;
        }
      } else if (d.events&128) pumpdownBlock=NeedRoughingPermit;
      if (profile) switch (pumpdownBlock) {
        case ArmFirst: d.rejected|=1UL<<30; break;
        case CloseValvesFirst: d.rejected|=1UL<<31; break;
        case NeedPressure: d.rejected|=1UL<<21; break;
        case NeedRoughingPermit:
          if (!(s.basic&128)) d.rejected|=1UL<<17;
          if (!released) d.rejected|=1UL<<12;
          break;
        case NeedTurboPermit:
          if (!(s.basic&512)) d.rejected|=1UL<<19;
          if (!(s.basic&1024)) d.rejected|=1UL<<20;
          if (!released) d.rejected|=1UL<<12;
          break;
        default: break;
      }
    }
    const bool startVent=!stop && ventAllowed && armed() && !(d.events&(4|8|128)) && ventEdge;
    if (startVent) {
      pumpdownBlock=ReadyToStart;
      overrideOpen=overrideClose=0;
      manualVentPending=false;
      enter(VentPreparation,s.time);
    }
    const bool maintenanceManual=manualRequest && armed() && !stop && !startVent && !(d.events&(4|8|128));
    if (maintenanceManual) {
      if (closeRequests&Vent) manualVentPending=false;
      if ((openRequests&Vent) && !(closeRequests&Vent) && !manualVentPending) {
        manualVentPending=true;
        manualVentSince=s.time;
      }
      enter(Armed,s.time);
      overrideOpen=overrideClose=0;
    }
    const bool autoPumping=sequenceActive() && !ventSequence();
    bool isolateCryo=false;
    if (profile && autoPumping && !(d.events&(4|8|128))) {
      overrideOpen&=~closeRequests;
      overrideClose|=closeRequests;
      const uint32_t utc=profile->utc;
      const bool clockUnavailable=!utc;
      if (clockUnavailable) isolateCryo=!clockWasUnavailable;
      else {
        const uint32_t day=estDay(utc);
        const uint32_t latestCutoff=day-(estSecondOfDay(utc)<cryoCutoffEst);
        if (!lastCryoCutoffDay) lastCryoCutoffDay=day-1;
        if (latestCutoff>lastCryoCutoffDay) {
          lastCryoCutoffDay=latestCutoff;
          isolateCryo=true;
        }
      }
      clockWasUnavailable=clockUnavailable;
      if (isolateCryo) {
        cryoHold=clockUnavailable?CryoClockHold:CryoScheduledHold;
        overrideOpen&=~Cryo;
        overrideClose|=Cryo;
      }
      // Give the operator manual control if they close the path required by a step in progress.
      if ((stage==Roughing && (closeRequests&Rough)) ||
          ((stage==Isolating || stage==HighVacuum) && (closeRequests&Turbo)))
        enter(Armed,s.time);
      else {
        advancePumpdown(s,*profile,roughClosed);
        // A manual reassertion of Roughing during roughdown cannot defeat isolation.
        if (stage==Isolating) overrideOpen&=~Rough;
      }
    } else if (sequenceActive() && !(d.events&(4|8|128))) {
      switch(stage) {
        case Roughing:
          if(!s.pressureValid) d.events|=32;
          else if(uint32_t(s.time-stageSince)>=cfg::roughdownMs) d.events|=32;
          else if(s.torr<=cfg::roughCrossoverTorr) enter(Isolating,s.time);
          break;
        case Isolating:
          if(!s.pressureValid || uint32_t(s.time-stageSince)>cfg::roughdownMs) d.events|=32;
          else if(!roughClosed && uint32_t(s.time-stageSince)>cfg::travelCloseMs) d.events|=16;
          else if(roughClosed && (s.positions&3)==1 && (d.status&turboPressurePermit)) enter(HighVacuum,s.time);
          break;
        case HighVacuum:
          if(uint32_t(s.time-stageSince)>=cfg::turboToCryoMs) d.events|=32;
          else if(command==Turbo && (s.positions&48)==32 &&
                  (d.status&(turboReady|turboPressurePermit))==(turboReady|turboPressurePermit) &&
                  (d.status&(cryoReady|cryoPressurePermit))==(cryoReady|cryoPressurePermit))
            enter(TurboIsolation,s.time);
          break;
        case TurboIsolation:
          if(!s.pressureValid || uint32_t(s.time-stageSince)>=cfg::turboToCryoMs) d.events|=32;
          else if(allClosed && (d.status&(cryoReady|cryoPressurePermit))==(cryoReady|cryoPressurePermit))
            enter(CryoHighVacuum,s.time);
          break;
        case VentPreparation:
          if(!s.pressureValid) d.events|=32;
          else if(roughClosed && (!profile || ventClosed) && (s.positions&243)==81 && (s.basic&64) && s.processSafe)
            enter(s.torr>=cfg::ventCompleteTorr?VentClosing:Venting,s.time);
          else if(uint32_t(s.time-stageSince)>cfg::travelCloseMs) {
            if(!roughClosed || (profile && !ventClosed) || (s.positions&243)!=81) d.events|=16;
            else if(uint32_t(s.time-stageSince)>cfg::ventMs) d.events|=32;
          }
          break;
        case Venting:
          if(!s.pressureValid || uint32_t(s.time-stageSince)>=cfg::ventMs) d.events|=32;
          else if(s.torr>=cfg::ventCompleteTorr) enter(VentClosing,s.time);
          break;
        case VentClosing:
          if(ventClosed && (s.positions&12)==4) enter(Armed,s.time);
          else if(uint32_t(s.time-stageSince)>cfg::travelCloseMs) d.events|=16;
          break;
        default: break;
      }
    }
    if (profile && autoPumping && sequenceActive()) {
      const uint8_t automatic=stage==Roughing?Rough:
        stage==HighVacuum||stage==TurboHold?Turbo:stage==CryoHighVacuum?Turbo|Cryo:0;
      d.attempt=(automatic | overrideOpen)&~overrideClose;
    } else if(sequenceActive()) d.attempt=stage==Roughing?Rough:stage==HighVacuum?Turbo:stage==CryoHighVacuum?Cryo:stage==Venting?Vent:0;
    else if(profile && stage==Armed) {
      d.attempt=command&(maintenance?15:pumpValves)&~closeRequests;
      if (maintenanceManual) d.attempt|=openRequests&pumpValves&~closeRequests;
      if (manualVentPending && (s.basic&64)) {
        d.attempt|=Vent;
        manualVentPending=false;
      } else if (manualVentPending && s.time-manualVentSince>=profile->modeIsolationMs) {
        d.attempt|=Vent; // The missing OFF proof rejects this request and reports the cause.
        d.events|=16;
      }
    } else if(s.mode==Manual && stage!=Stopped && stage!=Fault && !stop) d.attempt=s.selectors;

    d.igOffRequested=manualVentPending;
    if (profile && !maintenanceManual && openRequests && !stop && !(d.events&(4|8|128))) {
      const uint8_t opens=openRequests&pumpValves&~closeRequests&~(isolateCryo?Cryo:0);
      const uint8_t candidate=d.attempt|opens;
      if (!armed()) d.rejected|=1UL<<30;
      else if (ventSequence()) d.rejected|=1UL<<14;
      else if (opens) {
        const uint32_t candidateSite=d.site|(pumpPathsAllowed(candidate,s,roughClosed,profile)?8:0);
        auto refusal=evaluate(candidate,s.positions,d.status,candidateSite,d.events);
        if (stage==Isolating && (opens&Rough) && !pumpPathsAllowed(candidate|Turbo,s,roughClosed,profile))
          refusal|=1UL<<24;
        d.rejected|=refusal;
        if (!refusal) {
          if (sequenceActive()) { overrideOpen|=opens; overrideClose&=~opens; }
          d.attempt=candidate;
        }
      }
    }
    if (pumpPathsAllowed(d.attempt,s,roughClosed,profile)) d.site|=8;
    if ((maintenance && stage==Armed) || (profile && stage==VentPreparation)) d.site|=32;
    d.alarms=evaluate(d.attempt,s.positions,d.status,d.site,d.events);
    // After an intentional stop, supervise closing and input integrity. Opening
    // permissions for a valve still in travel cannot turn that stop into a trip.
    constexpr uint32_t stopMonitor=0x1fUL | (0xfUL<<6) | (1UL<<25) | (1UL<<27);
    constexpr uint32_t armRequiredNotice=1UL<<30;
    const bool stopped=profile?operatorStopped:stage==Stopped;
    const uint32_t tripAlarms=d.alarms & (d.modeIsolation ? stopMonitor :
      stopped ? stopMonitor|(1UL<<5) : ~armRequiredNotice);
    if (((wasArmed || armed() || stopped) && tripAlarms) || (tripAlarms&8192)) trip(tripAlarms,s.time,profile!=nullptr);
    if (!latch) silenced=false;
    if ((profile ? latch!=0 : stage==Fault) && armEdge) silenced=true;
    if (!profile && stage==Fault && !armEdge) latch|=tripAlarms;
    if (armEdge && !stop && neutral && allClosed && !d.alarms &&
        (s.mode==Manual || s.mode==Auto)) {
      pumpdownBlock=ReadyToStart;
      const bool legacyAcknowledgement=!profile && latch;
      latch=0;
      silenced=operatorStopped=false;
      enter(legacyAcknowledgement?Disarmed:Armed,s.time);
    }
    setCommand(armed() && !d.modeIsolation && !d.alarms && released ? d.attempt : 0,s.time);
    if (profile) {
      if (d.rejected) lastRefusal=d.rejected;
      else if (stop || startVent || (armEdge && previousStage!=stage) ||
               (pumpEdge && previousStage==Armed && sequenceActive()) ||
               (armed() && (s.pumpOpen || s.pumpClose))) lastRefusal=0;
    }
    primed=s.validPanel; previousMode=s.mode; previousPanelMode=s.panelMode;
    oldArm=s.arm; oldPump=s.pump; oldVent=s.vent;
  }
};
}
