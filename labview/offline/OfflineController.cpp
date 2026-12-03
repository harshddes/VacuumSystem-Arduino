#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <tuple>

// These values describe the offline exercise, in simulated Torr and milliseconds.
namespace installation {
constexpr bool autoPathQualified = true;
constexpr uint32_t travelOpenMs = 2400, travelCloseMs = 1600;
constexpr uint32_t pressureDwellMs = 600, roughdownMs = 40000, turboToCryoMs = 45000, ventMs = 12000;
constexpr float cryoEnterTorr = 1e-4f, cryoTripTorr = 2e-3f, turboEnterTorr = 0.03f, turboTripTorr = 0.05f;
constexpr float roughCrossoverTorr = 0.02f, ventCompleteTorr = 700;
constexpr uint16_t allowedPumpMasks = (1u << 1) | (1u << 4) | (1u << 8);
}
#include "../firmware/OptaTelemetry/Controller.h"
#include "../firmware/OptaTelemetry/IonGauge.h"

namespace {
using namespace maize;
constexpr uint32_t scanMs = 200, gateTravelMs = 600;
constexpr uint32_t igWarmupMs = 8000, igOffProofMs = 400, igStartTimeoutMs = 10000;
constexpr float atmosphere = 760;
constexpr float cgFloor = 1e-3f, igStartTorr = 1e-3f, igStopTorr = 2e-3f;
constexpr float roughDecayPerScan = 0.91f, highVacuumDecayPerScan = 0.94f;
constexpr unsigned ready = 1 | 2 | 4 | 8 | 16 | 64 | 128 | 256 | 512 | 1024;
enum Condition {
    Normal, PressureLost, AirLost, RoughNotReady, CryoNotReady, TurboNotReady, BackingLost,
    FilamentOn, LabDisabled, CoilFeedLost, VentInhibited, TurboStuck, CryoStuck,
    TurboConflict, CryoConflict, PanelInputsLost, Cg1Disconnected, Cg2Disconnected, IgStartFailure
};
constexpr unsigned missingStatus[] = {0, 0, 2, 128, 256, 512, 1024, 64, 4, 8, 0, 0, 0, 0, 0, 16, 0, 0, 0};

struct Model {
    Controller control;
    IonGauge ion;
    uint32_t now = 0;
    float pressure = atmosphere;
    unsigned cryoPosition = 1, turboPosition = 1, previousMode = Invalid, command = 0;
    unsigned stage = Disarmed, pumpdownBlock = ReadyToStart;
    uint32_t igOffSince = 0;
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
        if (!in || !std::isfinite(pressure) || pressure <= 0 || pressure > atmosphere ||
            cryoPosition > 2 || turboPosition > 2 || previousMode > Invalid ||
            command > 15 || stage > CryoHighVacuum || pumpdownBlock > NeedRoughingPermit ||
            control.latch > 0x7fffffff || ion.notice > IgStopping) return false;
        control.previousMode = Mode(previousMode);
        control.command = command;
        control.stage = Stage(stage);
        control.pumpdownBlock = PumpdownBlock(pumpdownBlock);
        return true;
    }
    void store(std::ostream& out) {
        previousMode = control.previousMode;
        command = control.command;
        stage = control.stage;
        pumpdownBlock = control.pumpdownBlock;
        out << std::setprecision(9) << '3';
        std::apply([&](const auto&... field) { ((out << ' ' << field), ...); }, fields());
    }
    unsigned position(unsigned current, unsigned index, Valve valve, bool stuck) const {
        if (stuck) return current;
        if (control.motion[index] && now-control.motionSince[index] < gateTravelMs) return 0;
        return control.command & valve ? 2 : 1;
    }
    IgFeedback igFeedback(Condition fault) const {
        return igOn || fault==FilamentOn ? IgProvenOn : IgProvenOff;
    }
    Snapshot tick(unsigned requests, Mode mode, Condition fault) {
        now += scanMs;
        if (control.command & Vent) pressure += (atmosphere-pressure)*0.23f;
        if (control.command & Rough) pressure = 0.01f+(pressure-0.01f)*roughDecayPerScan;
        if ((control.command & Turbo) && turboPosition==2)
            pressure = 2e-5f+(pressure-2e-5f)*highVacuumDecayPerScan;
        if ((control.command & Cryo) && cryoPosition==2)
            pressure = 6e-6f+(pressure-6e-6f)*highVacuumDecayPerScan;
        cryoPosition = position(cryoPosition, 0, Cryo, fault==CryoStuck);
        turboPosition = position(turboPosition, 1, Turbo, fault==TurboStuck);
        if (ion.command && fault!=IgStartFailure && now-ion.startTime>=igWarmupMs) igOn=true;
        if (!ion.command && now-igOffSince>=igOffProofMs) igOn=false;

        Snapshot s;
        s.time = now;
        s.validPanel = fault!=PanelInputsLost;
        if (s.validPanel) {
            s.selectors = requests & 15;
            s.positions = (s.selectors & Rough ? 2 : 1) | (s.selectors & Vent ? 8 : 4);
            s.mode = mode;
            s.arm = requests & 16;
            s.pump = requests & 32;
            s.vent = requests & 64;
        }
        s.positions |= (fault==TurboConflict ? 3 : turboPosition) << 4;
        s.positions |= (fault==CryoConflict ? 3 : cryoPosition) << 6;
        s.basic = ready & ~missingStatus[fault];
        const auto feedback=igFeedback(fault);
        if (feedback!=IgProvenOff) s.basic &= ~64u;
        if (!s.validPanel) s.basic &= 512u | 1024u; // Only base Opta readiness inputs survive.
        s.stopRequested = (requests & 128) != 0;
        s.roughClosure = (s.positions & 3)==1 && control.closedOutput(0, now);
        s.ventClosure = (s.positions & 12)==4 && control.closedOutput(1, now);
        s.processSafe = fault!=VentInhibited;
        const float cgTorr=std::max(cgFloor,pressure);
        const bool cgValid=fault!=PressureLost && fault!=Cg1Disconnected;
        s.pressureValid = fault!=PressureLost && (igOn || cgValid);
        s.torr = igOn ? pressure : cgTorr;
        control.tick(s, true);
        const bool wasOn=ion.command;
        const bool permitted=control.armed() && s.ventClosure && !s.vent && !(s.selectors&Vent) &&
                             !control.ventSequence() && !(control.command&Vent);
        ion.tick(now,true,permitted,control.highVacuumSequence(),requests&256,
                 cgValid && cgTorr<=igStartTorr,s.pressureValid && s.torr<igStopTorr,feedback,igStartTimeoutMs);
        if (wasOn && !ion.command) igOffSince=now;
        return s;
    }
};
}

int run() {
    Model model;
    unsigned requests, mode, fault;
    if (!(std::cin >> requests >> mode >> fault) || requests > 511 || mode > Auto || fault > IgStartFailure)
        return 1;
    if (!(std::cin >> std::ws).eof()) {
        unsigned version;
        if (!(std::cin >> version) || version != 3 || !model.load(std::cin) ||
            !(std::cin >> std::ws).eof()) return 1;
    }
    const auto condition=Condition(fault);
    auto s = model.tick(requests, Mode(mode), condition);
    const auto& c = model.control;
    const auto& d = c.d;
    static const char* modes[] = {"OFF","MANUAL","AUTO","MODE UNAVAILABLE"};
    static const char* stages[] = {"Disarmed","Armed","Roughing","Isolating roughing path","Turbo high vacuum",
                                   "Preparing to vent","Venting","Closing let-up","Fault latched",
                                   "Stopped by operator","Isolating Turbo for Cryo","Cryo high vacuum"};
    static const char* pumpdownNotices[] = {"Offline model ready","Pumpdown blocked - arm first",
        "Pumpdown blocked - wait for closure","Pumpdown blocked - pressure unavailable",
        "Pumpdown blocked - roughing unavailable"};
    static const char* names[] = {"Roughing","Let-up","Turbo","Cryo"};
    static const char* igStates[] = {"IG status unavailable","OFF","Starting filament","ON","OFF - pressure interlock",
        "OFF - vent, stop or arm interlock","OFF - start unconfirmed","OFF - operator selected","OFF - feedback lost",
        "Turning OFF"};
    const char* modelStatus=pumpdownNotices[c.pumpdownBlock];
    if (c.stage==HighVacuum)
        modelStatus=!(s.basic&256) ? "Waiting for Cryopump ready" : "Waiting for Cryo crossover pressure";
    model.store(std::cout);
    std::cout << '|' << modelStatus << '|' << modes[s.mode] << " / ";
    if (s.mode == Manual && c.sequenceActive()) std::cout << "AUTO - ";
    std::cout << stages[c.stage] << '|';
    if (s.pressureValid) std::cout << std::setprecision(4) << s.torr << " simulated Torr";
    else std::cout << "Pressure signal unavailable";
    std::cout << '|' << d.attempt << '|' << s.positions << '|' << d.status << '|' << d.site << '|'
        << d.events << '|' << c.latch << '|' << d.alarms << "|1|";
    bool first = true;
    for (unsigned i=0; i<4; ++i) {
        unsigned bit = 1u << i;
        if (!((c.command | s.selectors | d.attempt) & bit)) continue;
        if (!first) std::cout << ", ";
        std::cout << names[i] << (c.command & bit ? " OPEN command" : " request inhibited");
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
    else std::cout << (feedback==IgProvenOn ? "Unavailable" : igState==IgStarting ? "Starting" : "OFF");
    std::cout << '|' << (feedback==IgProvenOn) << '|' << igStates[igState] << '\n';
    return 0;
}

#ifdef _WIN32
int __stdcall WinMain(void*,void*,char*,int) { return run(); }
#else
int main() { return run(); }
#endif
