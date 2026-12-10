#include "Installation.h"
#include "Controller.h"
#include "Hornet.h"
#include "IonGauge.h"
#include "FaultHistory.h"
#include <cassert>
#include <iostream>

using namespace maize;
constexpr unsigned healthy=1|2|4|8|16|64|128|256|512|1024;
struct Rack {
    Controller c;
    Snapshot s;
    Rack(Mode mode=Manual) {
        s.mode=mode; s.basic=healthy; s.positions=85; s.pressureValid=true;
        s.validPanel=true; s.processSafe=true; s.torr=0.05f;
        scan(); scan(installation::travelCloseMs);
    }
    void scan(unsigned increment=10,bool released=true) {
        s.time+=increment;
        s.roughClosure=(s.positions&3)==1 && c.closedOutput(0,s.time);
        s.ventClosure=(s.positions&12)==4 && c.closedOutput(1,s.time);
        c.tick(s,released);
    }
    void arm() {s.arm=true; scan(); s.arm=false;scan();}
    void start(){s.pump=true;scan();s.pump=false;}
    void set(unsigned selectors) {
        s.selectors=selectors;
        s.positions=(s.positions&240) | ((selectors&Rough)?2:1) | ((selectors&Vent)?8:4);
    }
};
int main() {
    // Each source condition below independently inhibits the appropriate path.
    unsigned all=healthy|2048|4096|8192,site=31;
    for(unsigned v:{1u,2u,4u,8u}) assert(evaluate(v,85,all,site,0)==0);
    for(unsigned i=0;i<5;i++) assert(evaluate(0,85,all&~(1u<<i),site,0)&(1u<<i));
    assert(evaluate(0,85,all|32,site,0)&32);
    assert(evaluate(0,213,all,site,0)&64);
    assert(evaluate(0,117,all,site,0)&128);
    assert(evaluate(0,21,all,site,0)&256);
    assert(!(evaluate(0,21,all,site,1)&256));
    assert(evaluate(0,69,all,site,0)&512);
    assert(evaluate(0,85,all,site,4)&1024);
    assert(evaluate(0,85,all,site,8)&2048);
    assert(evaluate(0,85,all,0,0)&4096);
    for(unsigned pump:{1u,4u,8u}) {
        assert(evaluate(pump|Vent,85,all,site,0)&8192);
        assert(evaluate(pump,89,all,site,0)&16384);
    }
    for(unsigned p:{86u,101u,149u,21u}) assert(evaluate(Vent,p,all,site,0)&32768);
    for(unsigned i=0;i<9;i++){
        unsigned v[]={Vent,Rough,Cryo,Turbo,Turbo,Cryo,Cryo,Turbo,Rough};
        uint32_t bit=1u<<(16+i);
        if(i<8) assert(evaluate(v[i],85,all&~(1u<<(6+i)),site,0)&bit);
        else assert(evaluate(Rough,85,all,site&~8,0)&bit);
    }
    assert(evaluate(Vent,85,all,site&~16,0)&(1u<<28));
    for(unsigned e:{16u,32u,64u,128u,256u}) assert(evaluate(0,85,all,site,e)!=0);
    assert(evaluate(15,170,31|64,1|32,0)==0); // Manual Maintenance removes process-path checks only.
    assert(evaluate(15,170,31,1|32,0)==(1UL<<16));
    assert(evaluate(15,170,29|64,1|32,0)==2);
    assert(evaluate(15,250,31|64,1|32,0)&64);

    LetUpSwitch letUp;
    const uint32_t press=0xfffffff0u;
    assert(letUp.update(press-1,false,true,true)==NoLetUpAction);
    assert(letUp.update(press,true,true,true)==NoLetUpAction);
    assert(letUp.update(press+4999u,true,true,true)==NoLetUpAction);
    assert(letUp.update(press+4999u,false,true,true)==OpenLetUp);
    assert(letUp.update(10000,true,true,true)==NoLetUpAction);
    assert(letUp.update(15000,true,true,true)==GuardedVent);
    assert(letUp.update(15001,true,true,true)==NoLetUpAction);
    assert(letUp.update(15002,false,true,true)==NoLetUpAction);
    assert(letUp.update(16000,true,true,true)==NoLetUpAction);
    assert(letUp.update(21000,true,false,true)==NoLetUpAction); // Stop at the hold threshold.
    assert(letUp.update(21500,true,true,true)==NoLetUpAction);
    assert(letUp.update(21501,false,true,true)==NoLetUpAction);
    assert(letUp.update(22000,true,true,false)==GuardedVent);
    assert(letUp.update(22001,false,true,false)==NoLetUpAction);

    Rack startup;
    startup.c=Controller();
    startup.scan();startup.arm();
    assert(!startup.c.armed());
    startup.scan(installation::travelCloseMs);startup.arm();
    assert(startup.c.armed());

    Rack r; r.set(Rough);r.scan();assert(!r.c.command);
    r.arm();assert(!r.c.command); r.set(0);r.scan();r.arm();assert(r.c.stage==Armed);
    r.set(Rough);r.scan();assert(r.c.command==Rough);
    r.set(Rough|Vent);r.scan();assert(r.c.stage==Fault && !r.c.command && (r.c.latch&8192));
    r.set(Rough);r.scan();assert(!r.c.command);r.arm();assert(!r.c.command);
    r.set(0);r.scan(80);r.arm();assert(!r.c.armed());r.arm();assert(r.c.armed());
    r.set(Turbo);r.scan();assert(r.c.command==Turbo);
    r.s.positions=69;r.scan();assert(r.c.command==Turbo); // travelling
    r.s.positions=101;r.scan();assert(r.c.command==Turbo);
    r.s.basic &= ~1024u;r.scan();assert(!r.c.command && (r.c.latch&(1u<<20)));

    Rack crossPath;crossPath.arm();crossPath.set(Rough);crossPath.scan();
    assert(crossPath.c.command==Rough);
    crossPath.set(0);crossPath.scan();
    crossPath.set(Turbo);crossPath.scan();
    assert(!crossPath.c.command && (crossPath.c.latch&(1u<<24)));
    Rack gateTravel;gateTravel.arm();gateTravel.set(Cryo);gateTravel.scan();
    gateTravel.s.positions=21;gateTravel.set(0);gateTravel.scan();
    gateTravel.set(Rough);gateTravel.scan();
    assert(!gateTravel.c.command && (gateTravel.c.latch&(1u<<24)));
    Rack t;t.arm();t.set(Cryo);t.scan();assert(t.c.command==Cryo);
    t.s.positions=21;t.scan(61);assert(t.c.latch&(1u<<25));
    Rack lost;lost.arm();lost.set(Cryo);lost.scan();lost.s.positions=149;lost.scan();
    lost.s.torr=1.5f;lost.scan();assert(lost.c.command==Cryo); // below trip after authorized entry
    lost.s.pressureValid=false;lost.scan();assert(!lost.c.command && (lost.c.latch&(1u<<21)));
    Rack stop;stop.arm();stop.set(Rough);stop.scan();stop.s.basic&=~1u;
    stop.scan();assert(!stop.c.command && (stop.c.latch&1u));
    Rack manualToAuto;
    manualToAuto.arm();
    manualToAuto.set(Vent);manualToAuto.scan();assert(manualToAuto.c.command==Vent);
    manualToAuto.set(0);manualToAuto.scan();
    manualToAuto.start();
    assert(manualToAuto.c.pumpdownBlock==CloseValvesFirst && manualToAuto.c.armed() && !manualToAuto.c.latch);
    manualToAuto.scan(installation::travelCloseMs);
    manualToAuto.s.torr=5;manualToAuto.start();
    assert(manualToAuto.c.sequenceActive() && manualToAuto.c.command==Rough);
    manualToAuto.set(Turbo);manualToAuto.scan();
    assert(!manualToAuto.c.command && (manualToAuto.c.latch&1024u));
    Rack operatorStop(Auto);
    operatorStop.arm();operatorStop.s.torr=5;operatorStop.start();
    assert(operatorStop.c.command==Rough);
    operatorStop.s.stopRequested=true;operatorStop.s.pump=true;operatorStop.scan();
    assert(operatorStop.c.stage==Stopped && !operatorStop.c.latch && !operatorStop.c.command);
    operatorStop.s.stopRequested=false;operatorStop.scan();
    assert(operatorStop.c.stage==Stopped && !operatorStop.c.command);
    operatorStop.s.pump=false;operatorStop.scan(installation::travelCloseMs);operatorStop.arm();
    assert(operatorStop.c.stage==Armed && !operatorStop.c.command);
    Rack swap;swap.arm();swap.set(Rough);swap.scan();swap.s.mode=Auto;swap.scan();
    assert(!swap.c.command && !swap.c.armed());
    Rack config;config.s.arm=true;config.scan(10,false);assert(!config.c.armed());
    Rack autoRig(Auto);autoRig.s.torr=5;autoRig.arm();autoRig.start();assert(autoRig.c.command==Rough);
    autoRig.s.torr=0.5f;autoRig.scan();assert(!autoRig.c.command && autoRig.c.stage==Isolating);
    autoRig.scan(30);assert(!autoRig.c.command);autoRig.scan(40);assert(autoRig.c.command==Turbo);
    autoRig.s.positions=101;autoRig.scan();
    autoRig.s.torr=0.05f;autoRig.s.basic&=~256u;autoRig.scan();autoRig.scan();
    assert(autoRig.c.stage==HighVacuum && autoRig.c.command==Turbo);
    autoRig.s.basic|=256u;autoRig.scan();
    assert(autoRig.c.stage==TurboIsolation && !autoRig.c.command);
    auto jam=autoRig;
    jam.scan(61);
    assert(jam.c.latch&(1u<<25) && !jam.c.command);
    autoRig.s.positions=69;autoRig.scan();
    assert(autoRig.c.stage==TurboIsolation && !autoRig.c.command);
    autoRig.s.torr=0.2f;autoRig.s.positions=85;autoRig.scan();
    assert(autoRig.c.stage==TurboIsolation && !autoRig.c.command);
    autoRig.s.torr=0.05f;autoRig.scan();
    assert(!autoRig.c.command);
    autoRig.scan();
    assert(autoRig.c.stage==CryoHighVacuum && autoRig.c.command==Cryo);
    autoRig.s.positions=149;autoRig.scan();autoRig.s.vent=true;autoRig.scan();
    assert(!autoRig.c.command && autoRig.c.stage==VentPreparation);
    autoRig.s.vent=false;autoRig.s.positions=85;autoRig.s.basic&=~64u;autoRig.scan();
    assert(!autoRig.c.command);autoRig.s.basic|=64;autoRig.scan();assert(autoRig.c.command==Vent);
    autoRig.s.torr=12;autoRig.scan();assert(!autoRig.c.command && autoRig.c.stage==VentClosing);
    autoRig.scan(65);assert(autoRig.c.stage==Armed);
    Rack noBacking(Auto);noBacking.arm();noBacking.s.torr=5;noBacking.start();
    noBacking.s.torr=0.5f;noBacking.scan();assert(noBacking.c.stage==Isolating && !noBacking.c.command);
    noBacking.s.basic&=~1024u;noBacking.scan(65);
    assert(!noBacking.c.command && (noBacking.c.latch&(1u<<20)));
    Rack deadline(Auto);deadline.arm();deadline.s.torr=10;deadline.start();deadline.scan(1001);
    assert(deadline.c.latch&(1u<<26));
    Rack wrap; wrap.s.time=0xfffffff0u;wrap.arm();wrap.set(Cryo);wrap.scan();assert(wrap.c.command==Cryo);
    wrap.s.positions=21;wrap.scan(80);assert(wrap.c.latch&(1u<<25));

    IonGauge ig;
    ig.tick(5,true,true,true,true,false,false,IgProvenOff,1000);
    assert(!ig.command && ig.state(IgProvenOff)==IgPressureBlocked);
    ig.tick(10,true,true,true,false,true,true,IgProvenOff,1000);
    assert(ig.command && ig.state(IgProvenOff)==IgStarting);
    ig.tick(500,true,true,true,false,true,true,IgProvenOn,1000);
    assert(ig.command && ig.state(IgProvenOn)==IgOn);
    ig.tick(510,true,true,true,true,true,true,IgProvenOn,1000);
    assert(!ig.command && ig.state(IgProvenOn)==IgStopping);
    ig.tick(600,true,true,true,false,true,true,IgProvenOff,1000);
    assert(!ig.command && ig.state(IgProvenOff)==IgOffSelected);
    ig.tick(610,true,true,true,true,true,true,IgProvenOff,1000);
    ig.tick(1700,true,true,true,false,true,true,IgProvenOff,1000);
    assert(!ig.command && ig.state(IgProvenOff)==IgStartFailed);
    ig.tick(1710,true,true,true,true,true,true,IgProvenOff,1000);
    ig.tick(1720,true,false,false,false,true,true,IgProvenOn,1000);
    assert(!ig.command);

    IonGauge panelIg;
    IgPermits permits{true,true,true,true,true,true,true,false};
    panelIg.tickPanel(0,permits,false,IgProvenOff,5,1000);
    assert(!panelIg.command);
    panelIg.tickPanel(5,permits,false,IgProvenOff,5,1000);
    assert(panelIg.command);
    panelIg.tickPanel(6,permits,true,IgProvenOff,5,1000); // Cancel even before filament feedback.
    assert(!panelIg.command && panelIg.manualOff);
    panelIg.tickPanel(12,permits,false,IgProvenOff,5,1000);
    assert(!panelIg.command);
    panelIg.tickPanel(13,permits,true,IgProvenOff,5,1000);
    assert(panelIg.command && !panelIg.manualOff);
    permits.entryPressure=false;
    panelIg.tickPanel(14,permits,false,IgProvenOn,5,1000);
    permits.armed=false;
    panelIg.tickPanel(15,permits,false,IgProvenOn,5,1000);
    assert(panelIg.command);
    permits.holdPressure=false;
    panelIg.tickPanel(16,permits,false,IgProvenOn,5,1000);
    assert(!panelIg.command && panelIg.state(IgProvenOff)==IgPressureBlocked);
    permits.armed=permits.holdPressure=permits.entryPressure=true;
    permits.automatic=false;
    panelIg.tickPanel(17,permits,false,IgProvenOff,5,1000);
    panelIg.tickPanel(22,permits,false,IgProvenOff,5,1000);
    assert(!panelIg.command);
    panelIg.tickPanel(23,permits,true,IgProvenOff,5,1000);
    assert(panelIg.command);
    permits.independent=false;
    panelIg.tickPanel(24,permits,false,IgProvenOn,5,1000);
    assert(!panelIg.command);

    uint8_t query[9];
    assert(hornet::query(query,1,hornet::readCg1)==9 && query[8]==0xf1);
    uint8_t captured[]={0x2a,0x01,0x03,0x00,0x7f,0x2d,0x48,0x44,0x23};
    float torr;
    assert(hornet::decodePressure(captured,9,1,hornet::readCg1,torr)==hornet::Pressure && torr>800 && torr<802);
    assert(hornet::decodePressure(captured,9,1,hornet::readCg2,torr)==hornet::Unavailable);
    assert(hornet::decodePressure(captured,8,1,hornet::readCg1,torr)==hornet::Unavailable);
    auto updateReading=[&](uint8_t command,float pressure) {
        captured[2]=command;
        memcpy(captured+4,&pressure,sizeof pressure);
        captured[8]=hornet::checksum(captured,8);
    };
    updateReading(hornet::readCg2,1100.f);
    assert(hornet::decodePressure(captured,9,1,hornet::readCg2,torr)==hornet::NoSensor);
    updateReading(hornet::readIg,9.9e9f);
    assert(hornet::decodePressure(captured,9,1,hornet::readIg,torr)==hornet::Unavailable);
    updateReading(hornet::readIg,1e-4f);
    assert(hornet::decodePressure(captured,9,1,hornet::readIg,torr)==hornet::Pressure);
    captured[3]=2;captured[8]=hornet::checksum(captured,8);
    assert(hornet::decodePressure(captured,9,1,hornet::readIg,torr)==hornet::Unavailable);
    assert(hornet::query(query,1,hornet::readStatus)==5 && hornet::query(query,1,hornet::readControlStatus)==6);
    assert(hornet::query(query,1,hornet::readOverpressure)==8 && hornet::query(query,1,0x05)==0);
    uint8_t status[]={0x2a,1,hornet::readControlStatus,0xff,0x1f,0};
    uint16_t flags=0;
    status[5]=hornet::checksum(status,5);
    assert(hornet::decodeControlStatus(status,6,1,flags) && flags==0x1fff && (flags&hornet::faultMask)==0x3f8);
    assert(!hornet::decodeControlStatus(status,6,2,flags));
    assert(!hornet::decodeControlStatus(status,5,1,flags));
    status[3]^=2;
    assert(!hornet::decodeControlStatus(status,6,1,flags));
    uint8_t setting[]={0x2a,1,hornet::readOverpressure,0,0,0,0,0};
    const float trip=0.05f;
    memcpy(setting+3,&trip,sizeof trip);
    setting[7]=hornet::checksum(setting,7);
    assert(hornet::decodeOverpressure(setting,8,1)==trip);
    assert(hornet::decodeOverpressure(setting,8,2)==0);

    FaultHistory recent;
    assert(recent.observe(1,0,0,0,64));
    assert(!recent.observe(2,0,0,0,64));
    assert(recent.observe(3,1,0,0,64|16) && recent.entries[0].hornet==16 && recent.entries[0].tripped==1);
    assert(!recent.observe(4,1,0,0));
    assert(recent.observe(5,1,0,0,64));
    assert(recent.recorded==3 && recent.entries[0].hornet==64 && recent.entries[2].timestamp==1);
    std::cout<<"Controller permission, recovery, sequence and rollover checks passed\n";
}
