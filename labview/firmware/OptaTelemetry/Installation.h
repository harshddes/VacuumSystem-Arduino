#pragma once
#include <stdint.h>
// Replacement cabinet wiring schedule, not a survey of the old rack.
// Base I1..I8 = 1..8. D1608S I1..I16 = 9..24. Negative reverses polarity.
// Authorize a group only after checking the terminals and both physical states.
namespace installation {
constexpr bool cryoInputsVerified=false, turboInputsVerified=false;
constexpr bool selectorsVerified=false, panelAndReadinessVerified=false;
constexpr int cryoClosed=1, cryoOpen=2, turboClosed=3, turboOpen=4;
constexpr int turboAtSpeed=5, backingReady=6, ventProcessSafe=7;
constexpr int igToggle=8; // Proposed local IG pushbutton, assigned only after verification.
constexpr int selector[4]={9,10,11,12}; // Roughing, Let-up, Turbo, Cryo
// Spring-return panel uses selector[] for OPEN and these separate signed input numbers for CLOSE.
// Verify each contact and both expansion modules before enabling. E2 I1..I16 = 25..40.
constexpr bool springReturnPanel=false;
constexpr int selectorClose[4]={0,0,0,0};
constexpr float autoTurboCrossoverTorr=0;
// Verify both complementary contacts on the Normal / Maintenance key.
constexpr bool maintenanceSelectorVerified=false;
constexpr int normalContact=0, maintenanceContact=0;
constexpr uint32_t modeIsolationMs=0; // Qualified worst-case valve and filament-OFF verification deadline.
// A configured NTP server resynchronizes the Opta WiFi's UTC RTC. A blank SSID uses Ethernet.
constexpr char timeServer[]="", timeWifiSsid[]="", timeWifiPassphrase[]="";
constexpr int manual=13, automatic=14, arm=15, stopHealthy=16, pumpStart=17, ventStart=18;
constexpr int air=19, roughReady=20, cryoReady=21, filamentOff=22, lab=23, inhibitFeedback=24;
constexpr int openRelay[4]={1,2,3,4}; // Proposed new wiring in the same faceplate order
constexpr bool maintainedEnergizeToOpenVerified=false, installationReleased=false;
// D1608S Q1 switches the red 24 V fault indicator. Green is wired to the control rail.
constexpr bool faultLampWiringVerified=false;
// E2 Q1/Q2 serve the optional buzzer/filament-OFF interface. E2 Q3 is the optional Hornet digital IG enable.
constexpr bool autoPathQualified=false, buzzerWiringVerified=false, filamentOffInterfaceQualified=false;
constexpr uint32_t inputStableMs=0, travelOpenMs=0, travelCloseMs=0;
constexpr uint32_t pressureMaxAgeMs=0, pressureDwellMs=0, roughdownMs=0, turboToCryoMs=0, ventMs=0;
constexpr float cryoEnterTorr=0, cryoTripTorr=0, turboEnterTorr=0, turboTripTorr=0;
constexpr float roughCrossoverTorr=0, ventCompleteTorr=0;
// Bit n permits the complete simultaneous pump-path mask n (Rough=1, Turbo=4, Cryo=8).
constexpr uint16_t allowedPumpMasks=0;
constexpr bool hornetReadEnabled=false, hornetTorrVerified=false, chamberGaugeQualified=false;
constexpr bool hornetIgControlVerified=false, hornetIgPressureQualified=false, hornetStatusVerified=false;
// Use the verified chamber CG channel and its usable lower limit. IG control assumes a verified 100 uA DIGITAL mode.
constexpr uint8_t hornetAddress=1, chamberCgChannel=0; // Configure chamberCgChannel to CG1 (1) or CG2 (2).
constexpr float chamberCgFloorTorr=0, igStartTorr=0, igStopTorr=0;
constexpr uint32_t igStartTimeoutMs=0;
constexpr uint8_t address[4]={192,168,10,42}; // Address of this sketch on the new local Ethernet segment
}
