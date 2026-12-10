#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <tuple>

// These values describe the offline exercise, in simulated Torr and milliseconds.
namespace installation {
constexpr bool autoPathQualified = true;
constexpr uint32_t travelOpenMs = 2400, travelCloseMs = 1600;
constexpr uint32_t pressureDwellMs = 600, roughdownMs = 40000, turboToCryoMs = 45000, ventMs = 12000;
#ifdef MAIZE_OFFLINE_V2
constexpr float cryoEnterTorr = 0.08f, cryoTripTorr = 0.08f, turboEnterTorr = 0.50f, turboTripTorr = 0.50f;
constexpr uint16_t allowedPumpMasks = (1u<<1)|(1u<<4)|(1u<<8)|(1u<<12);
#else
constexpr float cryoEnterTorr = 1e-4f, cryoTripTorr = 2e-3f, turboEnterTorr = 0.03f, turboTripTorr = 0.05f;
constexpr uint16_t allowedPumpMasks = (1u << 1) | (1u << 4) | (1u << 8);
#endif
constexpr float roughCrossoverTorr = 0.02f, ventCompleteTorr = 700;
}
#include "../firmware/OptaTelemetry/Controller.h"
#include "../firmware/OptaTelemetry/IonGauge.h"
#include "../firmware/OptaTelemetry/FaultHistory.h"
#include "../firmware/OptaTelemetry/Hornet.h"

namespace {
using namespace maize;
#ifdef MAIZE_OFFLINE_V2
constexpr bool momentaryPanel = true;
#else
constexpr bool momentaryPanel = false;
#endif
constexpr unsigned stateVersion = momentaryPanel ? 10 : 3;
constexpr unsigned armRequest=1u<<4, pumpRequest=1u<<5, ventRequest=1u<<6, stopRequest=1u<<7, igRequest=1u<<8;
constexpr unsigned closeShift=9, valveMask=15;
constexpr unsigned requestMask = momentaryPanel ? ((valveMask<<closeShift) | 511u) & ~(ventRequest|Vent) : 511u;
enum LetUpInput { SameContact, ContactPressed, ContactReleased };
constexpr uint32_t scanMs = 200, gateTravelMs = 600;
constexpr float autoTurboCrossoverTorr = 0.10f;
constexpr uint32_t igWarmupMs = 8000, igOffProofMs = 400, igStartTimeoutMs = 10000;
constexpr uint32_t modeIsolationMs = 4000;
constexpr float atmosphere = 760;
constexpr float cgFloor = 1e-3f, igStartTorr = 1e-3f, igStopTorr = 2e-3f;
constexpr float roughDecayPerScan = 0.91f, highVacuumDecayPerScan = 0.94f;
constexpr unsigned ready = 1 | 2 | 4 | 8 | 16 | 64 | 128 | 256 | 512 | 1024;
enum Condition {
    Normal, PressureLost, AirLost, RoughNotReady, CryoNotReady, TurboNotReady, BackingLost,
    FilamentOn, LabDisabled, CoilFeedLost, VentInhibited, TurboStuck, CryoStuck,
    TurboConflict, CryoConflict, PanelInputsLost, Cg1Disconnected, Cg2Disconnected, IgStartFailure,
    ClockUnavailable, ModeSelectionLost, HornetOverpressure, HornetFilamentFault, HornetStatusLost, ControlPowerLost
};
constexpr unsigned missingStatus[] = {0, 0, 2, 128, 256, 512, 1024, 64, 4, 8, 0, 0, 0, 0, 0, 16, 0, 0, 0, 0,
                                      0, 0, 0, 0, 1|4|8|16};
const char* valveNames[] = {"Roughing","Let-up","Turbo","Cryo"};

void printHornetAlarms(std::ostream& out,uint32_t alarms) {
    const char* labels[]={"Emission control failure","Broken filament","Degas failure","Overpressure",
        "Ion current failure","Filament overvoltage","Filament overpower"};
    const char* separator="";
    for (unsigned i=0;i<7;i++) if (alarms&(1u<<(i+3))) {
        out << separator << labels[i];
        separator=", ";
    }
    if (alarms&hornet::startUnconfirmed) { out << separator << "Filament start unconfirmed"; separator=", "; }
    if (alarms&hornet::feedbackLost) out << separator << "Safety feedback lost";
}

void printClock(std::ostream& out,uint32_t utc) {
    if (!utc) {
        out << "Clock unavailable";
        return;
    }
    const auto second=estSecondOfDay(utc);
    out << std::setfill('0') << std::setw(2) << second/3600 << ':' << std::setw(2) << second/60%60 << ':'
        << std::setw(2) << second%60 << " EST" << std::setfill(' ');
}

struct Model {
    Controller control;
    IonGauge ion;
    FaultHistory history;
    uint32_t now = 0;
    float pressure = atmosphere;
    unsigned cryoPosition = 1, turboPosition = 1, previousMode = Invalid, command = 0;
    unsigned stage = Disarmed, pumpdownBlock = ReadyToStart;
    uint32_t igOffSince = 0;
    uint32_t hornetAlarms = 0;
    unsigned previousPanelMode = NormalOperation;
    unsigned letUpPhase = LetUpSwitch::WaitForRelease;
    bool letUpDown = false;
    bool igOn = false;

    // Each operating VI carries its own state between calls. No file, daemon or shared session state.
    auto fields() {
        return std::tie(now, pressure, cryoPosition, turboPosition, previousMode, command, stage, pumpdownBlock,
                        control.primed, control.oldArm, control.oldPump, control.oldVent, control.silenced,
                        control.latch, control.stageSince,
                        control.motion[0], control.motion[1], control.motionSince[0], control.motionSince[1],
                        control.below[0], control.below[1], control.belowSince[0], control.belowSince[1],
                        control.qualifiedBelow[0], control.qualifiedBelow[1],
                        control.settling[0], control.settling[1], control.unsensedCloseSince[0],
                        control.unsensedCloseSince[1], ion.command, ion.autoAttempted, ion.provedOn,
                        ion.notice, ion.startTime, igOffSince, igOn);
    }
    bool load(std::istream& in) {
        std::apply([&](auto&... field) { (in >> ... >> field); }, fields());
        if constexpr (momentaryPanel) {
            in >> control.overrideOpen >> control.overrideClose >> control.cryoHold >> control.clockWasUnavailable
               >> control.lastCryoCutoffDay >> control.lastRefusal
               >> history.recorded >> history.observedLatch >> history.observedHornet
               >> previousPanelMode >> control.modePrimed >> control.isolationPending >> control.isolationSince
               >> control.operatorStopped >> control.manualVentPending >> control.manualVentSince
               >> letUpPhase >> control.letUp.since >> letUpDown
               >> ion.manualOff >> ion.retryRequired >> ion.belowEntry >> ion.belowEntrySince;
            for (auto& event : history.entries)
                in >> event.timestamp >> event.cause >> event.request >> event.tripped >> event.hornet;
        }
        if (!in || !std::isfinite(pressure) || pressure <= 0 || pressure > atmosphere ||
            cryoPosition > 2 || turboPosition > 2 || previousMode > Invalid ||
            command > 15 || stage > (momentaryPanel ? TurboHold : CryoHighVacuum) || pumpdownBlock > NeedTurboPermit ||
            control.latch > 0x7fffffff || ion.notice > IgGaugeFault || history.recorded > faultHistoryCapacity ||
            (previousPanelMode!=NormalOperation && previousPanelMode!=MaintenanceOperation && previousPanelMode!=PanelModeUnavailable) ||
            letUpPhase > LetUpSwitch::Consumed ||
            control.overrideOpen > pumpValves || control.overrideClose > pumpValves || control.cryoHold > CryoScheduledHold)
            return false;
        control.previousMode = Mode(previousMode);
        control.previousPanelMode = PanelMode(previousPanelMode);
        control.letUp.phase = LetUpSwitch::Phase(letUpPhase);
        control.command = command;
        control.stage = Stage(stage);
        control.pumpdownBlock = PumpdownBlock(pumpdownBlock);
        return true;
    }
    void store(std::ostream& out) {
        previousMode = control.previousMode;
        previousPanelMode = control.previousPanelMode;
        command = control.command;
        stage = control.stage;
        pumpdownBlock = control.pumpdownBlock;
        out << std::setprecision(9) << stateVersion;
        std::apply([&](const auto&... field) { ((out << ' ' << field), ...); }, fields());
        if constexpr (momentaryPanel) {
            out << ' ' << control.overrideOpen << ' ' << control.overrideClose << ' ' << control.cryoHold
                << ' ' << control.clockWasUnavailable << ' ' << control.lastCryoCutoffDay << ' ' << control.lastRefusal
                << ' ' << history.recorded << ' ' << history.observedLatch << ' ' << history.observedHornet
                << ' ' << previousPanelMode << ' ' << control.modePrimed << ' ' << control.isolationPending
                << ' ' << control.isolationSince << ' ' << control.operatorStopped << ' ' << control.manualVentPending
                << ' ' << control.manualVentSince << ' ' << control.letUp.phase << ' ' << control.letUp.since
                << ' ' << letUpDown << ' ' << ion.manualOff
                << ' ' << ion.retryRequired << ' ' << ion.belowEntry << ' ' << ion.belowEntrySince;
            for (const auto& event : history.entries)
                out << ' ' << event.timestamp << ' ' << event.cause << ' ' << event.request << ' ' << event.tripped << ' ' << event.hornet;
        }
    }
    unsigned position(unsigned current, unsigned index, Valve valve, bool stuck) const {
        if (stuck) return current;
        if (control.motion[index] && now-control.motionSince[index] < gateTravelMs) return 0;
        return control.command & valve ? 2 : 1;
    }
    IgFeedback igFeedback(Condition fault) const {
        if (fault==HornetStatusLost || fault==ControlPowerLost) return IgUnknown;
        return igOn || fault==FilamentOn ? IgProvenOn : IgProvenOff;
    }
    void readMomentaryRequests(Snapshot& s, unsigned requests) const {
        const unsigned closes=(requests>>closeShift)&valveMask;
        const unsigned opens=(requests&valveMask)&~closes;
        s.panelNeutral=!(opens|closes) && !letUpDown;
        s.pumpOpen=opens&pumpValves;
        s.pumpClose=closes;
    }
    Snapshot tick(unsigned requests,unsigned mode,Condition fault,uint32_t utc,LetUpInput contact,uint32_t inputTime) {
        now += scanMs;
        if (control.command & Vent) pressure += (atmosphere-pressure)*0.23f;
        else {
            if ((control.command & Rough) && (!momentaryPanel || pressure>0.01f))
                pressure = 0.01f+(pressure-0.01f)*roughDecayPerScan;
            if ((control.command & Turbo) && turboPosition==2)
                pressure = 2e-5f+(pressure-2e-5f)*highVacuumDecayPerScan;
            if ((control.command & Cryo) && cryoPosition==2)
                pressure = 6e-6f+(pressure-6e-6f)*highVacuumDecayPerScan;
        }
        cryoPosition = position(cryoPosition, 0, Cryo, fault==CryoStuck);
        turboPosition = position(turboPosition, 1, Turbo, fault==TurboStuck);
        const uint32_t reported=fault==HornetOverpressure ? 1u<<6 : fault==HornetFilamentFault ? 1u<<4 : 0;
        if (ion.command && fault!=IgStartFailure && now-ion.startTime>=igWarmupMs) igOn=true;
        if (reported || fault==ControlPowerLost) igOn=false;
        if (!ion.command && now-igOffSince>=igOffProofMs) igOn=false;

        Snapshot s;
        s.time = now;
        s.inputTime = inputTime;
        s.validPanel = fault!=PanelInputsLost && fault!=ControlPowerLost;
        s.mode = momentaryPanel ? Manual : s.validPanel ? Mode(mode) : Invalid;
        if constexpr (momentaryPanel) {
            if (contact!=SameContact) letUpDown=contact==ContactPressed;
            s.letUpOpen=letUpDown;
            s.panelMode=fault==ModeSelectionLost || fault==ControlPowerLost ? PanelModeUnavailable :
                mode==1?MaintenanceOperation:NormalOperation;
            s.positions=(control.command&Rough?2:1)|(control.command&Vent?8:4);
        }
        s.stopRequested = requests & stopRequest;
        if (s.validPanel) {
            if constexpr (momentaryPanel) readMomentaryRequests(s, requests);
            else {
                s.selectors = requests & valveMask;
                s.vent = requests & ventRequest;
            }
            const auto unsensed=momentaryPanel ? control.command : s.selectors;
            s.positions = (unsensed & Rough ? 2 : 1) | (unsensed & Vent ? 8 : 4);
            s.arm = requests & armRequest;
            s.pump = requests & pumpRequest;
        }
        s.positions |= (fault==TurboConflict ? 3 : turboPosition) << 4;
        s.positions |= (fault==CryoConflict ? 3 : cryoPosition) << 6;
        s.basic = ready & ~missingStatus[fault];
        const auto feedback=igFeedback(fault);
        if (feedback!=IgProvenOff || (momentaryPanel && ion.command)) s.basic &= ~64u;
        if (!s.validPanel) s.basic &= 512u | 1024u; // Only base Opta readiness inputs survive.
        s.roughClosure = (s.positions & 3)==1 && control.closedOutput(0, now);
        s.ventClosure = (s.positions & 12)==4 && control.closedOutput(1, now);
        s.processSafe = fault!=VentInhibited;
        const float cgTorr=std::max(cgFloor,pressure);
        const bool cgValid=fault!=PressureLost && fault!=Cg1Disconnected;
        s.pressureValid = fault!=PressureLost && (igOn || cgValid);
        s.torr = igOn ? pressure : cgTorr;
        const PumpdownProfile profile{autoTurboCrossoverTorr,utc,modeIsolationMs};
        control.tick(s,true,momentaryPanel,momentaryPanel?&profile:nullptr);
        const bool wasOn=ion.command;
        const bool ventActive=control.ventSequence() || (control.command&Vent);
        if constexpr (momentaryPanel) {
            const bool independent=s.validPanel && (s.basic&4) && !control.d.modeIsolation && s.ventClosure &&
                !ventActive && !control.d.igOffRequested;
            const IgPermits permits{independent,control.armed(),true,
                cgValid && cgTorr<=igStartTorr && (s.basic&64), cgValid && cgTorr<igStopTorr,
                cgValid,feedback!=IgUnknown && !reported,reported!=0};
            ion.tickPanel(now,permits,(requests&igRequest) && !control.d.modeIsolation,feedback,
                          installation::pressureDwellMs,igStartTimeoutMs);
            hornetAlarms=reported;
            if (ion.retryRequired && ion.notice==IgStartFailed) hornetAlarms|=hornet::startUnconfirmed;
            if (ion.retryRequired && ion.notice==IgFeedbackLost) hornetAlarms|=hornet::feedbackLost;
            history.observe(utc,control.latch,control.d.rejected,control.d.operatorRequest,hornetAlarms);
        } else {
            const bool permitted=control.armed() && s.ventClosure && !s.vent && !(s.selectors&Vent) && !ventActive;
            ion.tick(now,true,permitted,control.highVacuumSequence(),requests&igRequest,
                     cgValid && cgTorr<=igStartTorr,s.pressureValid && s.torr<igStopTorr,feedback,igStartTimeoutMs);
        }
        if (wasOn && !ion.command) igOffSince=now;
        return s;
    }
};
}

int run(const char* args) {
    Model model;
    unsigned requests, mode, fault, contact=SameContact;
    uint32_t inputTime=0;
    if (!(std::cin >> requests >> mode >> fault) || (requests & ~requestMask) ||
        mode>(momentaryPanel ? 1u : unsigned(Auto)) || fault>(momentaryPanel ? ControlPowerLost : IgStartFailure) ||
        (momentaryPanel && (!(std::cin >> contact >> inputTime) || contact>ContactReleased)))
        return 1;
    if (!(std::cin >> std::ws).eof()) {
        unsigned version;
        if (!(std::cin >> version) || version != stateVersion || !model.load(std::cin) ||
            !(std::cin >> std::ws).eof()) return 1;
    }
    const auto condition=Condition(fault);
    uint32_t utc=0;
    if constexpr (momentaryPanel) {
        auto seconds=int64_t(std::time(nullptr));
        if (*args) {
            // Verification can exercise a known wall time without changing the PC clock.
            constexpr char prefix[]="--test-utc=";
            if (std::strncmp(args,prefix,sizeof prefix-1)!=0) return 1;
            char* end;
            seconds=std::strtoll(args+sizeof prefix-1,&end,10);
            if (*end || !validUtc(seconds)) return 1;
        }
        if (condition!=ClockUnavailable && validUtc(seconds)) utc=uint32_t(seconds);
    }
    auto s = model.tick(requests,mode,condition,utc,LetUpInput(contact),inputTime);
    const auto& c = model.control;
    const auto& d = c.d;
    static const char* modes[] = {"OFF","MANUAL","AUTO","MODE UNAVAILABLE"};
    static const char* stages[] = {"Disarmed","Armed","Roughing","Isolating roughing path","Turbo high vacuum",
                                   "Preparing to vent","Venting","Closing let-up","Fault latched",
                                   "Stopped by operator","Isolating Turbo for Cryo","Cryo high vacuum",
                                   "Turbo hold"};
    static const char* pumpdownNotices[] = {"Offline model ready","Pumpdown blocked - arm first",
        "Pumpdown blocked - wait for closure","Pumpdown blocked - pressure unavailable",
        "Pumpdown blocked - roughing unavailable","Pumpdown blocked - Turbo/backing unavailable"};
    static const char* igStates[] = {"IG status unavailable","OFF","Starting filament","ON","OFF - pressure interlock",
        momentaryPanel ? "OFF - vent or arm interlock" : "OFF - vent, stop or arm interlock",
        "OFF - start unconfirmed","OFF - operator selected","OFF - feedback lost",
        "Turning OFF", "OFF - Hornet fault"};
    const char* modelStatus=pumpdownNotices[c.pumpdownBlock];
    if (c.stage==HighVacuum)
        modelStatus=!(s.basic&256) ? "Waiting for Cryopump ready" : "Waiting for Cryo crossover pressure";
    if constexpr (momentaryPanel) {
        switch (c.stage) {
            case Disarmed:
                modelStatus=c.latch ? "Clear the interlocks and confirm valve closure. Press Arm / Reset once to arm." :
                    c.operatorStopped ? "Stopped by operator. Confirm closure, release the switches and press Arm / Reset." :
                    "With all valves closed and switches released, press Arm / Reset to arm.";
                break;
            case Armed:
                if (c.pumpdownBlock==ReadyToStart) modelStatus="Ready for valve commands.";
                break;
            case Roughing: modelStatus="Roughing the chamber for Turbo crossover."; break;
            case Isolating: modelStatus="Waiting for Roughing closure and Turbo crossover permits."; break;
            case VentPreparation: modelStatus="Closing pump paths and waiting for filament OFF and vent permission."; break;
            case Venting: modelStatus="Venting the isolated chamber."; break;
            case VentClosing: modelStatus="Waiting for Let-up closure."; break;
            case CryoHighVacuum: modelStatus="Holding vacuum with the qualified pump paths."; break;
            case TurboHold:
                modelStatus="Holding vacuum with the selected pump paths.";
                if (!(c.command&Cryo) && c.cryoHold==CryoScheduledHold)
                    modelStatus="Cryo isolated by the 21:00 EST cutoff.";
                else if (!(c.command&Cryo) && c.cryoHold==CryoClockHold)
                    modelStatus=utc ? "Cryo isolated after clock loss. A permitted manual opening is available."
                                    : "Cryo isolated because the clock is unavailable.";
                break;
            default: break;
        }
        if (d.modeIsolation) modelStatus=s.panelMode==PanelModeUnavailable ?
            "Check the mode selector. Opening outputs and IG are inhibited." :
            "Mode change. Waiting for all valves CLOSED and filament OFF.";
        else if (c.manualVentPending) modelStatus="Waiting for filament OFF before opening Let-up.";
    }
    model.store(std::cout);
    std::cout << '|' << modelStatus << '|';
    if constexpr (momentaryPanel) {
        if (c.sequenceActive()) std::cout << "Armed / ";
    } else {
        std::cout << modes[s.mode] << " / ";
        if (s.mode == Manual && c.sequenceActive()) std::cout << "AUTO - ";
    }
    std::cout << (momentaryPanel && c.stage==CryoHighVacuum ? "High-vacuum hold" : stages[c.stage]) << '|';
    if (s.pressureValid) std::cout << std::setprecision(4) << s.torr << " simulated Torr";
    else std::cout << "Pressure signal unavailable";
    std::cout << '|' << d.attempt << '|' << s.positions << '|' << d.status << '|' << d.site << '|'
        << d.events << '|' << c.latch << '|' << d.alarms << "|1|";
    bool first = true;
    for (unsigned i=0; i<4; ++i) {
        unsigned bit = 1u << i;
        if (!((c.command | s.selectors | d.attempt) & bit)) continue;
        if (!first) std::cout << ", ";
        std::cout << valveNames[i] << (c.command & bit ? " OPEN command" : " request inhibited");
        first = false;
    }
    if (first) std::cout << "All opening outputs off";
    // The two unsensed paths display commands. The gate lamps display endpoint feedback.
    // Keep this display word separate from the raw observations fed to the interlock.
    unsigned lamps=(s.positions&0xf0) | (c.command&Rough ? 2u : 1u) | (c.command&Vent ? 8u : 4u);
    std::cout << '|' << unsigned(s.selectors) << '|' << (s.validPanel ? 15 : 0) << '|' << lamps << '|';
    const bool second=(model.now/1400)%2;
    const char* channel=second ? "CG2" : "CG1";
    if (condition==(second ? Cg2Disconnected : Cg1Disconnected)) std::cout << "NO " << channel;
    else {
        std::cout << channel << "   ";
        if (condition==PressureLost) std::cout << "Unavailable";
        else {
            if (model.pressure<cgFloor) std::cout << "<= ";
            std::cout << std::setprecision(4) << std::max(cgFloor,model.pressure) << " Torr";
        }
    }
    const auto feedback=model.igFeedback(condition);
    const auto igState=model.ion.state(feedback);
    std::cout << '|';
    if (model.igOn && condition!=PressureLost) std::cout << std::setprecision(4) << model.pressure << " Torr";
    else std::cout << (feedback==IgUnknown || feedback==IgProvenOn ? "Unavailable" : igState==IgStarting ? "Starting" : "OFF");
    std::cout << '|' << (feedback==IgProvenOn) << '|' << igStates[igState];
    if constexpr (momentaryPanel) {
        std::cout << '|';
        printClock(std::cout,utc);
        for (unsigned i=0;i<faultHistoryCapacity;i++) {
            std::cout << '|';
            if (i<model.history.recorded) {
                const auto& event=model.history.entries[i];
                printClock(std::cout,event.timestamp);
                std::cout << (event.tripped ? "  TRIP" : event.cause ? "  REFUSED" : "  HORNET");
                for (unsigned valve=0;valve<4;valve++)
                    if (event.request&(1u<<valve)) std::cout << "  " << valveNames[valve] << " OPEN";
                if (event.request&pumpdownRequest) std::cout << "  Pumpdown";
                std::cout << "  -  ";
                if (event.hornet) {
                    printHornetAlarms(std::cout,event.hornet);
                    if (event.cause) std::cout << " / ";
                }
            }
            std::cout << '|' << model.history.entries[i].cause;
        }
        std::cout << '|' << d.rejected << '|' << c.lastRefusal;
        std::cout << '|' << (s.panelMode==NormalOperation?"Normal":
                             s.panelMode==MaintenanceOperation?"Maintenance":"Mode unavailable") << '|';
        if (model.hornetAlarms) printHornetAlarms(std::cout,model.hornetAlarms);
        else if (feedback==IgUnknown) std::cout << "Hornet status unavailable";
        else std::cout << "100 uA / Filament 1 / No reported faults";
    }
    std::cout << '\n';
    return 0;
}

#ifdef _WIN32
int __stdcall WinMain(void*,void*,char* args,int) { return run(args); }
#else
int main(int count,char* args[]) { return count<=2 ? run(count==2 ? args[1] : "") : 1; }
#endif
