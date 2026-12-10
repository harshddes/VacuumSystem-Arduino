#if defined(ARDUINO_AVR_UNO)
#include "UnoBench.h"
#else
#include "Installation.h"
#include <OptaBlue.h>
#include <ArduinoRS485.h>
#include <Ethernet.h>
#include <mbed.h>
#include <UDPSocket.h>
#include "Controller.h"
#include "Hornet.h"
#include "IonGauge.h"
#include "OptaServices.h"
using namespace Opta;
using namespace maize;
constexpr uint16_t port=44820;
const int basePins[]={A0,A1,A2,A3,A4,A5,A6,A7}, relayPins[]={D0,D1,D2,D3};
UDPSocket udp;
bool udpBound;
uint32_t lastBind;
maize::Controller control;
IonGauge ion;
Snapshot field;
opta_services::FaultStore faultStore;
opta_services::ClockSync clockSync;
uint32_t sequence,sampled,gaugeStarted,igStatusReceived;
uint64_t rawBits,stableBits,validBits,previousAvailable;
uint32_t changedAt[40];
uint8_t previousOpen,previousClose;
bool switchInputsPrimed;
uint8_t rx[10],rxLength;
bool waiting,released,igInputPrimed,oldIgButton;
IgFeedback igFeedback=IgUnknown;
unsigned gaugeIndex=0, chamberSource=0;
constexpr uint8_t pressureReads[]={hornet::readCg1,hornet::readCg2,hornet::readIg};
constexpr uint8_t settingReads[]={hornet::readEmission,hornet::readFilament,hornet::readOverpressure};
constexpr bool fullHornetStatus=cfg::springReturnPanel || cfg::hornetStatusVerified;
constexpr uint32_t gaugeDisplayAgeMs=2400, hornetSettingsAgeMs=4500;
unsigned settingIndex;
uint16_t hornetStatus;
bool hornetStatusKnown;
uint32_t gaugeAlarms;
uint32_t settingReceived[3];
uint8_t emission, filament;
float overpressure;
struct GaugeReading {
  float torr=0;
  uint32_t received=0;
  hornet::ReadingState state=hornet::Unavailable;
  bool usable(uint32_t now,uint32_t maxAge) const {
    return maxAge && state==hornet::Pressure && now-received<=maxAge;
  }
};
GaugeReading gauges[3];

uint8_t gaugeCommand() {
  if (gaugeIndex<3) return pressureReads[gaugeIndex];
  if (gaugeIndex==3) return fullHornetStatus?hornet::readControlStatus:hornet::readStatus;
  return settingReads[settingIndex];
}

void updateGauge(uint32_t now) {
  if (!cfg::hornetReadEnabled) return;
  // Capture excess bytes so long frames cannot pass a first-nine-bytes check.
  for (unsigned i = 0; i < 24 && RS485.available(); ++i) {
    uint8_t b = RS485.read();
    if (waiting && rxLength < sizeof(rx)) rx[rxLength++] = b;
  }
  if (waiting && now - gaugeStarted >= 180) {
    waiting = false;
    const auto code=gaugeCommand();
    if (gaugeIndex<3) {
      auto& gauge=gauges[gaugeIndex];
      gauge.state=hornet::decodePressure(rx,rxLength,cfg::hornetAddress,code,gauge.torr);
      gauge.received=now;
    } else if (gaugeIndex==3) {
      igFeedback=IgUnknown;
      if (code==hornet::readControlStatus) {
        hornetStatusKnown=hornet::decodeControlStatus(rx,rxLength,cfg::hornetAddress,hornetStatus);
        if (hornetStatusKnown) igFeedback=hornetStatus&(hornet::filamentOn|hornet::degasActive) ? IgProvenOn : IgProvenOff;
      } else if (hornet::validReply(rx,rxLength,cfg::hornetAddress,code) && rx[3]<=1) {
        igFeedback=rx[3] ? IgProvenOn : IgProvenOff;
      }
      igStatusReceived=now;
    } else {
      const uint8_t value=hornet::validReply(rx,rxLength,cfg::hornetAddress,code)?rx[3]:0;
      if (code==hornet::readEmission) emission=value==hornet::emission100uA || value==hornet::emission4mA?value:0;
      else if (code==hornet::readFilament) filament=value==1 || value==2?value:0;
      else overpressure=hornet::decodeOverpressure(rx,rxLength,cfg::hornetAddress);
      settingReceived[settingIndex]=now;
      settingIndex=(settingIndex+1)%3;
    }
    gaugeIndex=(gaugeIndex+1)%(fullHornetStatus?5:4);
  }
  if (!waiting && now - gaugeStarted >= 200) {
    uint8_t query[9];
    const unsigned size=hornet::query(query,cfg::hornetAddress,gaugeCommand());
    RS485.noReceive();
    RS485.beginTransmission();
    RS485.write(query,size);
    RS485.endTransmission();
    RS485.receive();
    rxLength = 0;
    gaugeStarted = now;
    waiting = true;
  }
}

IgFeedback currentIgFeedback(uint32_t now,uint32_t maxAge) {
  return maxAge && now-igStatusReceived<=maxAge ? igFeedback : IgUnknown;
}

bool igInterfaceQualified() {
  return cfg::hornetIgControlVerified && cfg::igStartTorr>=cfg::chamberCgFloorTorr &&
    cfg::igStartTorr>0 && cfg::igStopTorr>cfg::igStartTorr && cfg::igStopTorr<=hornet::igMaxTorr &&
    (!cfg::springReturnPanel || cfg::hornetStatusVerified) &&
    cfg::igStartTimeoutMs>=8000;
}

bool assigned(int n) { return n && abs(n)<=(cfg::springReturnPanel ? 40 : 24); }
uint64_t inputBit(int n) { return 1ULL<<(abs(n)-1); }
bool known(int n) { return assigned(n) && (validBits & inputBit(n)); }
bool active(int n) {
  return known(n) && (bool(stableBits & inputBit(n))==(n>0));
}
// A falling protective contact removes permission immediately; recovery must debounce.
bool healthy(int n) {
  return active(n) && bool(rawBits & inputBit(n))==(n>0);
}
bool exclusiveProof(int selected,int other) {
  return known(other) && !active(other) && bool(rawBits & inputBit(other))!=(other>0) && healthy(selected);
}
bool qualifiedInstallation() {
  const int pins[]={cfg::selector[0],cfg::selector[1],cfg::selector[2],cfg::selector[3],
    cfg::turboClosed,cfg::turboOpen,cfg::cryoClosed,cfg::cryoOpen,
    cfg::arm,cfg::stopHealthy,cfg::pumpStart,cfg::air,cfg::lab,cfg::inhibitFeedback,
    cfg::roughReady,cfg::cryoReady,cfg::filamentOff,cfg::turboAtSpeed,cfg::backingReady,cfg::ventProcessSafe};
  uint64_t allocated=0;
  const auto allocate=[&](int n) {
    if(!assigned(n) || (allocated&inputBit(n))) return false;
    allocated|=inputBit(n);
    return true;
  };
  for(int n:pins) if(!allocate(n)) return false;
  if(cfg::springReturnPanel) {
    for(int n:cfg::selectorClose) if(!allocate(n)) return false;
    if(cfg::maintenanceSelectorVerified && (!allocate(cfg::normalContact) || !allocate(cfg::maintenanceContact))) return false;
    if(!cfg::modeIsolationMs || cfg::modeIsolationMs<cfg::travelCloseMs || cfg::pressureMaxAgeMs<=1000) return false;
  } else if(!allocate(cfg::manual) || !allocate(cfg::automatic) || !allocate(cfg::ventStart)) return false;
  if(cfg::hornetIgControlVerified && (!assigned(cfg::igToggle) ||
      (allocated&inputBit(cfg::igToggle)) || !igInterfaceQualified())) return false;
  uint8_t outputs=0;
  for(int n:cfg::openRelay) {
    if(n<1 || n>4 || (outputs&(1u<<(n-1)))) return false;
    outputs|=1u<<(n-1);
  }
  const bool autoLimits=cfg::springReturnPanel ?
    cfg::autoTurboCrossoverTorr>cfg::chamberCgFloorTorr && cfg::autoTurboCrossoverTorr<=cfg::turboEnterTorr &&
      cfg::autoTurboCrossoverTorr<cfg::ventCompleteTorr &&
      (cfg::allowedPumpMasks&(1u<<(Turbo|Cryo))) :
    cfg::roughCrossoverTorr>0 && cfg::roughCrossoverTorr<cfg::turboEnterTorr &&
      cfg::cryoEnterTorr<cfg::roughCrossoverTorr && cfg::ventCompleteTorr>cfg::roughCrossoverTorr;
  return cfg::cryoInputsVerified && cfg::turboInputsVerified && cfg::selectorsVerified && cfg::panelAndReadinessVerified && cfg::installationReleased && cfg::maintainedEnergizeToOpenVerified &&
    cfg::inputStableMs && cfg::travelOpenMs && cfg::travelCloseMs && cfg::pressureMaxAgeMs &&
    cfg::pressureDwellMs && cfg::cryoEnterTorr>0 && cfg::cryoTripTorr>=cfg::cryoEnterTorr &&
    cfg::turboEnterTorr>0 && cfg::turboTripTorr>=cfg::turboEnterTorr && cfg::allowedPumpMasks &&
    cfg::hornetReadEnabled && cfg::hornetTorrVerified && cfg::chamberGaugeQualified &&
    cfg::chamberCgChannel>=1 && cfg::chamberCgChannel<=2 && cfg::chamberCgFloorTorr>0 &&
    (cfg::cryoEnterTorr>cfg::chamberCgFloorTorr || (cfg::hornetIgPressureQualified && igInterfaceQualified())) &&
    (!cfg::autoPathQualified || (cfg::roughdownMs && cfg::turboToCryoMs && cfg::ventMs && autoLimits &&
      (cfg::allowedPumpMasks&(1u<<Rough)) && (cfg::allowedPumpMasks&(1u<<Turbo)) &&
      (cfg::allowedPumpMasks&(1u<<Cryo))));
}
void readContacts(uint32_t now) {
  uint64_t bits=0, available=255;
  for(int i=0;i<8;i++) if(digitalRead(basePins[i])) bits|=1UL<<i;
  for (unsigned index=0;index<(cfg::springReturnPanel?2u:1u) && index<OptaController.getExpansionNum();++index) {
    const auto type=OptaController.getExpansionType(index);
    if(type!=EXPANSION_OPTA_DIGITAL_STS && type!=EXPANSION_OPTA_DIGITAL_MEC) continue;
    DigitalExpansion e(OptaController.getExpansion(index));
    if(e && e.execute(GET_DIGITAL_INPUT)==EXECUTE_OK) {
      const auto offset=8+16*index;
      available|=0xffffULL<<offset;
      for(int i=0;i<16;i++) if(e.digitalRead(i,false)) bits|=1ULL<<(i+offset);
    }
  }
  if(!cfg::selectorsVerified) {
    for(int n:cfg::selector) if(assigned(n)) available &= ~inputBit(n);
    for(int n:cfg::selectorClose) if(assigned(n)) available &= ~inputBit(n);
  }
  if(!cfg::cryoInputsVerified) for(int n:{cfg::cryoOpen,cfg::cryoClosed}) if(assigned(n)) available &= ~inputBit(n);
  if(!cfg::turboInputsVerified) for(int n:{cfg::turboOpen,cfg::turboClosed}) if(assigned(n)) available &= ~inputBit(n);
  if(!cfg::panelAndReadinessVerified) for(int n:{cfg::manual,cfg::automatic,cfg::arm,cfg::stopHealthy,cfg::pumpStart,cfg::ventStart,
      cfg::air,cfg::roughReady,cfg::cryoReady,cfg::filamentOff,cfg::lab,cfg::inhibitFeedback,cfg::turboAtSpeed,cfg::backingReady,cfg::ventProcessSafe})
    if(assigned(n)) available &= ~inputBit(n);
  validBits &= available;
  for(unsigned i=0;i<(cfg::springReturnPanel?40u:24u);i++) {
    uint64_t bit=1ULL<<i;
    if(!(available&bit)) continue;
    if(!((previousAvailable)&bit) || ((rawBits^bits)&bit)) {
      changedAt[i]=now;
      // First sample after disconnect must qualify. Existing contacts retain their debounced state.
      if(!(previousAvailable&bit)) validBits &= ~bit;
    }
    if(now-changedAt[i]>=cfg::inputStableMs) {
      stableBits=(stableBits&~bit)|(bits&bit);
      validBits|=bit;
    }
  }
  previousAvailable=available; rawBits=bits;
}
unsigned gate(int closeInput,int openInput) {
  if(!known(closeInput) || !known(openInput)) return 0;
  return (active(closeInput)?1:0)|(active(openInput)?2:0);
}
bool auxiliaryHealthy=true;
bool writeModule(unsigned index,uint8_t type,uint8_t bits,uint8_t assignedOutputs) {
  if(OptaController.getExpansionNum()<=index ||
      OptaController.getExpansionType(index)!=type) return false;
  DigitalExpansion e(OptaController.getExpansion(index));
  if(!e) return false;
  for(unsigned i=0;i<8;i++) if(assignedOutputs&(1u<<i))
    e.digitalWrite(i,(bits&(1u<<i))?HIGH:LOW,false);
  return e.execute(SET_DIGITAL_OUTPUT)==EXECUTE_OK;
}
bool writeAuxiliary() {
  if(cfg::faultLampWiringVerified)
    writeModule(0,EXPANSION_OPTA_DIGITAL_STS,control.latch?1:0,1);
  uint8_t installed=(cfg::buzzerWiringVerified?1:0)|(cfg::filamentOffInterfaceQualified?2:0)|
    (cfg::hornetIgControlVerified?4:0);
  if(!installed || (!released && !cfg::hornetIgControlVerified)) return true;
  bool requestOff=control.stage==VentPreparation || control.stage==Venting ||
      (field.mode==Manual && (field.selectors&Vent)) || control.d.modeIsolation || control.d.igOffRequested ||
      (control.command&Vent);
  uint8_t bits=released ? ((control.latch && !control.silenced?1:0)|(requestOff?2:0)|(ion.command?4:0)) : 0;
  return writeModule(1,EXPANSION_OPTA_DIGITAL_MEC,bits,installed);
}

void readPanel(Snapshot& s) {
  s.validPanel=known(cfg::arm)&&known(cfg::stopHealthy)&&known(cfg::pumpStart);
  s.arm=active(cfg::arm); s.pump=active(cfg::pumpStart);
  if (!cfg::springReturnPanel) {
    s.validPanel=s.validPanel&&known(cfg::manual)&&known(cfg::automatic)&&known(cfg::ventStart);
    for (unsigned i=0;i<4;i++) {
      if (!known(cfg::selector[i])) s.validPanel=false;
      if (active(cfg::selector[i])) s.selectors|=1u<<i;
      if (i<2 && known(cfg::selector[i])) s.positions|=(active(cfg::selector[i])?2u:1u)<<(2*i);
    }
    s.mode=known(cfg::manual)&&known(cfg::automatic)?Mode(active(cfg::manual)+2*active(cfg::automatic)):Invalid;
    s.vent=active(cfg::ventStart);
    return;
  }

  s.mode=Manual;
  if (cfg::maintenanceSelectorVerified) {
    s.panelMode=PanelModeUnavailable;
    if (exclusiveProof(cfg::normalContact,cfg::maintenanceContact)) s.panelMode=NormalOperation;
    else if (exclusiveProof(cfg::maintenanceContact,cfg::normalContact)) s.panelMode=MaintenanceOperation;
  }
  uint8_t open=0,close=0;
  for (unsigned i=0;i<4;i++) {
    if (!known(cfg::selector[i]) || !known(cfg::selectorClose[i])) s.validPanel=false;
    if (active(cfg::selector[i])) open|=1u<<i;
    if (active(cfg::selectorClose[i])) close|=1u<<i;
  }
  s.letUpOpen=open&Vent;
  s.panelNeutral=!(open|close);
  s.validPanel=s.validPanel && !(open&close);
  if (s.validPanel && switchInputsPrimed) {
    s.pumpOpen=open&~previousOpen&pumpValves;
    s.pumpClose=close&~previousClose;
  }
  switchInputsPrimed=s.validPanel;
  previousOpen=open; previousClose=close;
  s.positions=(control.command&Rough?2:1)|(control.command&Vent?8:4);
}

void scan(uint32_t now) {
  readContacts(now);
  Snapshot s;
  s.time=s.inputTime=now;
  readPanel(s);
  s.positions|=gate(cfg::turboClosed,cfg::turboOpen)<<4;
  s.positions|=gate(cfg::cryoClosed,cfg::cryoOpen)<<6;
  const auto feedback=currentIgFeedback(now,cfg::pressureMaxAgeMs);
  const bool statusFresh=hornetStatusKnown && feedback!=IgUnknown;
  const uint32_t reported=statusFresh ? hornetStatus&hornet::faultMask : 0;
  const bool filamentsOff=healthy(cfg::filamentOff) &&
    (!cfg::hornetIgControlVerified || (feedback==IgProvenOff && (!cfg::springReturnPanel || !ion.command)));
  s.basic=(healthy(cfg::stopHealthy)?1:0)|(healthy(cfg::air)?2:0)|(healthy(cfg::lab)?4:0)|
    (healthy(cfg::inhibitFeedback)?8:0)|(s.validPanel?16:0)|(filamentsOff?64:0)|
    (healthy(cfg::roughReady)?128:0)|(healthy(cfg::cryoReady)?256:0)|(healthy(cfg::turboAtSpeed)?512:0)|
    (healthy(cfg::backingReady)?1024:0);
  s.roughClosure=(s.positions&3)==1 && control.closedOutput(0,now);
  s.ventClosure=(s.positions&12)==4 && control.closedOutput(1,now);
  s.processSafe=healthy(cfg::ventProcessSafe);
  chamberSource=0;
  const unsigned cg=cfg::chamberCgChannel;
  float cgTorr=0;
  if(cfg::hornetTorrVerified && cfg::chamberGaugeQualified && cg>=1 && cg<=2) {
    const auto& convection=gauges[cg-1];
    if(convection.usable(now,cfg::pressureMaxAgeMs)) {
      // Treat a finite below-range measurement as the qualified bound, never as its raw value.
      cgTorr=convection.torr>=cfg::chamberCgFloorTorr ? convection.torr : cfg::chamberCgFloorTorr;
      chamberSource=cg;
      s.torr=cgTorr;
    }
    // Above the qualified overlap, retain the higher pressure if the gauges disagree.
    const auto& ig=gauges[2];
    if(feedback==IgProvenOn && cfg::hornetIgPressureQualified && ig.usable(now,cfg::pressureMaxAgeMs) &&
       (!cfg::springReturnPanel || (cgTorr>0 && statusFresh && !reported)) &&
       (cgTorr<=cfg::igStartTorr || ig.torr>=cgTorr)) {
      chamberSource=3;
      s.torr=ig.torr>=hornet::igMinTorr ? ig.torr : hornet::igMinTorr;
    }
  }
  s.pressureValid=chamberSource!=0;
  if(!auxiliaryHealthy) s.basic &= ~16u;
  const auto utc=opta_services::utcClock();
  const PumpdownProfile profile{cfg::autoTurboCrossoverTorr,utc,cfg::modeIsolationMs};
  control.tick(s,released,cfg::springReturnPanel,cfg::springReturnPanel?&profile:nullptr);
  const bool igInputKnown=known(cfg::igToggle);
  const bool igButton=igInputKnown && active(cfg::igToggle);
  const bool igPressed=igInputPrimed && igButton && !oldIgButton;
  igInputPrimed=igInputKnown;
  oldIgButton=igButton;
  gaugeAlarms=reported;
  const bool ventActive=control.ventSequence() || (control.command&Vent);
  if (cfg::springReturnPanel) {
    const bool emissionFresh=emission && now-settingReceived[0]<=hornetSettingsAgeMs;
    const bool tripFresh=overpressure>0 && now-settingReceived[2]<=hornetSettingsAgeMs;
    const bool profileMismatch=cfg::hornetIgControlVerified &&
      ((statusFresh && (hornetStatus&(hornet::dualConvection|hornet::frontPanel|hornet::degasActive))) ||
       (emissionFresh && emission!=hornet::emission100uA) || (tripFresh && cfg::igStopTorr>=overpressure));
    if (profileMismatch) gaugeAlarms|=hornet::profileMismatch;
    const bool pressureKnown=cgTorr>0;
    const bool independent=released && igInterfaceQualified() && igInputKnown && s.validPanel &&
      healthy(cfg::lab) && auxiliaryHealthy && !control.d.modeIsolation && s.ventClosure &&
      !ventActive && !control.d.igOffRequested;
    const IgPermits permits{independent,control.armed(),true,
      pressureKnown && cgTorr<=cfg::igStartTorr && filamentsOff,
      pressureKnown && cgTorr<cfg::igStopTorr && s.torr<cfg::igStopTorr,pressureKnown,
      statusFresh && emissionFresh && tripFresh && !profileMismatch && !reported,
      bool(gaugeAlarms)};
    ion.tickPanel(now,permits,igPressed && !control.d.modeIsolation,feedback,cfg::pressureDwellMs,cfg::igStartTimeoutMs);
    if (ion.retryRequired && ion.notice==IgStartFailed) gaugeAlarms|=hornet::startUnconfirmed;
    if (ion.retryRequired && ion.notice==IgFeedbackLost) gaugeAlarms|=hornet::feedbackLost;
  } else {
    const bool igPermitted=released && control.armed() && s.ventClosure && !s.vent && !(s.selectors&Vent) && !ventActive;
    ion.tick(now,igInterfaceQualified() && igInputKnown,igPermitted,control.highVacuumSequence(),igPressed,
             cgTorr>0 && cgTorr<=cfg::igStartTorr,s.pressureValid && s.torr<cfg::igStopTorr,feedback,cfg::igStartTimeoutMs);
  }
  if(released) for(int i=0;i<4;i++) digitalWrite(relayPins[cfg::openRelay[i]-1],(control.command&(1u<<i))?HIGH:LOW);
  field=s;
  auxiliaryHealthy=writeAuxiliary();
  if(!auxiliaryHealthy && released) {
    control.d.status&=~16u;
    control.d.alarms|=16;
    control.trip(16,now,cfg::springReturnPanel); control.setCommand(0,now);
    ion.command=ion.provedOn=false;
    for(int p:relayPins) digitalWrite(p,LOW);
  }
  faultStore.observe(utc,control.latch,control.d.rejected,control.d.operatorRequest,gaugeAlarms,ion.manualOff);
  sampled=now; ++sequence;
}

void readClockSetup() {
  // Local USB configuration while disarmed. Never wait for bytes or issue valve commands.
  static char line[20];
  static unsigned length=0;
  for (unsigned i=0;i<24 && Serial.available();++i) {
    const int ch=Serial.read();
    if (ch=='\r') continue;
    if (ch=='\n') {
      if (length==15 && !memcmp(line,"TIME ",5) && !control.armed() && !control.command) {
        line[length]=0;
        char* end=nullptr;
        const auto utc=strtoul(line+5,&end,10);
        if (end==line+length && validUtc(utc)) set_time(time_t(utc));
      }
      length=0;
    } else if (length<sizeof line) line[length++]=char(ch);
  }
}

void replyFaults(const SocketAddress& peer,const char* nonce,bool diagnostics) {
  char packet[320];
  const auto& log=faultStore.history;
  unsigned recorded=0;
  for (unsigned i=0;i<log.recorded;i++) if (diagnostics || log.entries[i].cause) ++recorded;
  int count=snprintf(packet,sizeof packet,"MAIZE%cH,%s,%s,%lu,%u",diagnostics?'5':'4',nonce,faultStore.storageStatus(),
    (unsigned long)opta_services::utcClock(),recorded);
  if(count<0 || size_t(count)>=sizeof packet) return;
  for(unsigned i=0;i<log.recorded;i++) {
    const auto& e=log.entries[i];
    if (!diagnostics && !e.cause) continue;
    int length=snprintf(packet+count,sizeof packet-count,",%lu:%lx:%x:%lx",
      (unsigned long)e.timestamp,(unsigned long)e.cause,(unsigned)e.request,(unsigned long)e.tripped);
    if(length<0 || size_t(length)>=sizeof packet-count) return;
    count+=length;
    if (diagnostics) {
      length=snprintf(packet+count,sizeof packet-count,":%lx",(unsigned long)e.hornet);
      if(length<0 || size_t(length)>=sizeof packet-count) return;
      count+=length;
    }
  }
  udp.sendto(peer,packet,count);
}

const char* gaugeText(unsigned index,uint32_t now,char (&value)[24]) {
  const auto& g=gauges[index];
  if(!cfg::hornetTorrVerified || now-g.received>gaugeDisplayAgeMs) return "-";
  if(g.state==hornet::NoSensor) return "NC";
  if(g.state!=hornet::Pressure) return "-";
  float floor=index==2 ? hornet::igMinTorr : index+1==cfg::chamberCgChannel ? cfg::chamberCgFloorTorr : 0;
  if(g.torr<floor) snprintf(value,sizeof value,"<%.7g",(double)floor);
  else snprintf(value,sizeof value,"%.7g",(double)g.torr);
  return value;
}

void reply() {
  // Neither cable loss nor a blocked display client can delay the local control scan.
  if(Ethernet.linkStatus()!=LinkON) {
    if(udpBound) { udp.close(); udpBound=false; }
    return;
  }
  if(!udpBound) {
    if(millis()-lastBind<1000) return;
    lastBind=millis();
    if(udp.open(Ethernet.getNetwork())!=NSAPI_ERROR_OK) return;
    udp.set_blocking(false);
    if(udp.bind(port)!=NSAPI_ERROR_OK) { udp.close(); return; }
    udpBound=true;
  }
  SocketAddress peer;
  char req[20];
  int size=udp.recvfrom(&peer,req,sizeof(req));
  if(size!=18 || req[17]!='\n') return;
  const bool diagnostics=memcmp(req,"MAIZE5 R ",9)==0;
  const bool extended=diagnostics || memcmp(req,"MAIZE4 R ",9)==0;
  const bool history=memcmp(req,"MAIZE5 H ",9)==0 || memcmp(req,"MAIZE4 H ",9)==0;
  if(!extended && !history && memcmp(req,"MAIZE3 R ",9)) return;
  for(int i=9;i<17;i++) if(!isxdigit((unsigned char)req[i])) return;
  req[17]=0;
  if(history) { replyFaults(peer,req+9,req[5]=='5'); return; }
  const auto now=millis();
  char pressure[32]="-";
  uint32_t pressureAge=0;
  if(extended && field.pressureValid) {
    snprintf(pressure,sizeof pressure,"%.8g",(double)field.torr);
    pressureAge=now-gauges[chamberSource-1].received;
  } else if(!extended && cfg::hornetTorrVerified && gauges[0].usable(now,cfg::pressureMaxAgeMs)) {
    snprintf(pressure,sizeof pressure,"%.8g",(double)gauges[0].torr);
    pressureAge=now-gauges[0].received;
  }
  unsigned selKnown=0,displaySelectors=field.selectors;
  if (cfg::springReturnPanel) {
    // The legacy desktop display uses its unsensed selector fields for the reported valve state.
    selKnown=3;
    displaySelectors=((field.positions&3)==2?Rough:0)|((field.positions&12)==8?Vent:0);
  } else for(int i=0;i<4;i++) if(known(cfg::selector[i])) selKnown|=1u<<i;
  char packet[320];
  const Decision &d=control.d;
  auto stage=control.stage;
  // Keep the stop reason on the existing wire. The spring-return HMI shows it under Disarmed.
  if (extended && cfg::springReturnPanel && stage==Disarmed && control.operatorStopped && !control.latch) stage=Stopped;
  if ((!diagnostics && stage>CryoHighVacuum) || (!extended && stage>Fault)) stage=HighVacuum;
  int count=snprintf(packet,sizeof packet,"MAIZE%c,%s,%lu,%lu,%u,%u,%u,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%u,%s,%lu,%u",
    diagnostics?'5':extended?'4':'3',req,(unsigned long)sequence,(unsigned long)sampled,(unsigned)field.mode,(unsigned)stage,
    displaySelectors,(unsigned long)field.positions,(unsigned long)d.attempt,(unsigned long)d.status,
    (unsigned long)d.site,(unsigned long)d.events,(unsigned long)d.alarms,(unsigned long)control.latch,control.command,
    pressure,(unsigned long)pressureAge,selKnown);
  if(count<0 || size_t(count)>=sizeof packet) return;
  if(extended) {
    char cg1[24],cg2[24],ig[24];
    auto feedback=currentIgFeedback(now,gaugeDisplayAgeMs);
    unsigned state=igInterfaceQualified() && released ? ion.state(feedback) : feedback==IgProvenOn ? IgOn : feedback==IgProvenOff ? IgOff : IgUnavailable;
    if (!diagnostics && state==IgGaugeFault) state=IgInterlockBlocked;
    int suffix=snprintf(packet+count,sizeof packet-count,",%s,%s,%s,%u,%u,%u",
      gaugeText(0,now,cg1),gaugeText(1,now,cg2),feedback==IgProvenOn ? gaugeText(2,now,ig) : "-",
      (unsigned)feedback,chamberSource,state);
    if(suffix<0 || size_t(suffix)>=sizeof packet-count) return;
    count+=suffix;
  }
  if (diagnostics) {
    char raw[8]="-", trip[24]="-";
    if (hornetStatusKnown && now-igStatusReceived<=gaugeDisplayAgeMs) snprintf(raw,sizeof raw,"%u",unsigned(hornetStatus));
    if (overpressure && now-settingReceived[2]<=hornetSettingsAgeMs) snprintf(trip,sizeof trip,"%.7g",double(overpressure));
    const unsigned currentEmission=now-settingReceived[0]<=hornetSettingsAgeMs ? emission : 0;
    const unsigned currentFilament=now-settingReceived[1]<=hornetSettingsAgeMs ? filament : 0;
    const int suffix=snprintf(packet+count,sizeof packet-count,",%u,%u,%s,%u,%u,%s,%lu,%lu,%u",
      cfg::springReturnPanel?(unsigned)field.panelMode:4u,(unsigned)d.modeIsolation,raw,currentEmission,currentFilament,trip,
      (unsigned long)gaugeAlarms,(unsigned long)control.lastRefusal,0u);
    if(suffix<0 || size_t(suffix)>=sizeof packet-count) return;
    count+=suffix;
  }
  udp.sendto(peer,packet,count);
}
void setup() {
  released=qualifiedInstallation();
  for(int p:basePins) pinMode(p,INPUT);
  for(int p:relayPins) { digitalWrite(p,LOW); pinMode(p,OUTPUT); }
  faultStore.begin();
  if (cfg::springReturnPanel && faultStore.igOffSelected) {
    ion.manualOff=true;
    ion.notice=IgOffSelected;
  }
  OptaController.begin();
  if(cfg::hornetReadEnabled) { RS485.begin(19200,SERIAL_8N1); RS485.receive(); }
  IPAddress ip(cfg::address[0],cfg::address[1],cfg::address[2],cfg::address[3]);
  IPAddress gateway(cfg::address[0],cfg::address[1],cfg::address[2],1);
  Ethernet.begin(nullptr,ip,gateway,gateway,IPAddress(255,255,255,0),0,0);
  clockSync.begin(Ethernet.getNetwork());
  mbed::Watchdog::get_instance().start(4000);
  scan(millis());
}
void loop() {
  OptaController.update();
  uint32_t now=millis();
  updateGauge(now);
  if(now-sampled>=20) scan(now);
  if(cfg::springReturnPanel) readClockSetup();
  clockSync.service();
  faultStore.service(now);
  reply();
  mbed::Watchdog::get_instance().kick();
  // Give the lower-priority flash and clock services time between control scans.
  rtos::ThisThread::sleep_for(std::chrono::milliseconds(1));
}
#endif
