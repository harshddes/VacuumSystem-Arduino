# MAIZE vacuum rack

Open **MAIZE Vacuum.lvproj** in desktop LabVIEW. Under **My Computer**, open **MAIZE Vacuum Console.vi** and press **Ctrl+R**. **End session** stops the display. The Opta runs its own control loop when the PC is disconnected.

To operate the panel without a board, open the separate [MAIZE Offline project](offline/MAIZE%20Offline.lvproj). Its [offline controls and exercises](offline/README.md) cover manual requests, pumpdown, venting and fault recovery.

The four valve lamps show **red for OPEN**, **green for CLOSED**, and **grey for unknown or contradictory gate position**. Roughing and Let-up lamps show the opening commands. Turbo and Cryo show actual gate feedback. The original maintained-selector bench build also displays the physical lever position. Loss of telemetry clears all four indications. [Replacement faceplate](MAIZE_Front_Panel_Opta.svg), [offline console](offline/README.md)

| Rack position | Valve | Source of the lamp |
|---|---|---|
| Upper left | Roughing | Controller opening command |
| Upper middle | Let-up | Controller opening command |
| Upper right | Turbo gate | Turbo gate OPEN and CLOSED contacts |
| Lower right | Cryo gate | Cryo gate OPEN and CLOSED contacts |

A gate with both contacts active shows **CONFLICT**. A gate between endpoints shows **UNKNOWN**. The controller allows an interval between contacts during movement and trips if a gate misses its deadline. **Opening outputs** identifies the commands the Opta issued and any manual requests it inhibited.

The **CG pressure** readout alternates CG1 and CG2 from the same Hornet about every 1.5 seconds. A channel reported disconnected appears as **NO CG1** or **NO CG2**. **IG pressure** and the green **IG** lamp use Hornet pressure and filament feedback. **Hornet diagnostics** shows the reported faults, operating flags, emission setting, filament selection and 100 µA pressure trip setting. The rack has a local **IG On / Off** pushbutton. The offline v2 button runs the same command logic with modeled readings.

## Test with an Arduino Uno R3

On the LabVIEW panel, the lever is the **left-hand graphic** in each valve group and the colored lamp is on its right. The lever follows the physical switch over USB on the bench. The dark circle with no lever means there is no current selector reading. Use the switch or jumper wired to the Uno to change the request.

The [bench test screenshot](Front%20Panel.png) shows the lever positions and the expected LabVIEW response to conflicting Roughing and Let-up requests. It was captured using a test frame with the Uno disconnected.

The Uno runs the shared controller and drives low-voltage test LEDs. Use the Uno's own GND for every switch or jumper below. Keep the bench circuit electrically separate from the rack, its 24 V I/O, its interlock power and its valve coils. For each external LED, connect the output through a 330 Ω series resistor to the LED anode and connect the cathode to GND.

| Function | Uno pins | Bench connection |
|---|---|---|
| Four toggles | D2 Roughing, D3 Let-up, D4 Turbo, D5 Cryo | Connect each SPST toggle between its pin and GND. Grounded requests OPEN. Floating requests CLOSED. A jumper can stand in for a switch. |
| Turbo feedback | D6 CLOSED, D7 OPEN | Ground only the active endpoint. Start with D6 grounded. |
| Cryo feedback | D8 CLOSED, D9 OPEN | Ground only the active endpoint. Start with D8 grounded. |
| ARM/RESET | D10 | Momentary connection to GND, then release. |
| Combined bench permissive | D11 | Ground to enable bench readiness. Removing this jumper forces an inhibit. |
| OPEN command LEDs | D12 Roughing, D13 Let-up, A0 Turbo, A1 Cryo | Optional external LEDs. The Uno's built-in D13 LED also reports Let-up OPEN command. |
| Bench pressure input | A2 | For a low reading, ground A2. For a high reading, leave A2 disconnected. For an adjustable reading, put a 10 kΩ potentiometer across the Uno's 5 V and GND with its wiper on A2. |
| Optional AUTO inputs | A3 AUTO mode, A4 PUMPDOWN, A5 VENT | Leave A3 open for MANUAL. Ground A3 to select AUTO. With all four valve toggles at CLOSED, momentarily ground A4 or A5 to start the corresponding sequence after arming. |

1. Connect the Uno by USB. Close Serial Monitor so the bench bridge can own its COM port.
2. In PowerShell from the repository root, run `powershell -ExecutionPolicy Bypass -File .\labview\Start-UnoBench.ps1 -Upload`. This uploads the bench build to the Uno. If autodetection finds no unique Uno, add its Arduino IDE port, for example `-Port COM5`. Omit `-Upload` on later starts when the bench sketch is already loaded. You can also upload `OptaTelemetry.ino` from Arduino IDE with **Arduino Uno** selected and use the launcher without `-Upload`.
3. In the LabVIEW project opened by the launcher, run **MAIZE Vacuum Console.vi**. Look for **UNO R3 BENCH** under Controller link. The launcher uses a temporary project copy so your Opta address is preserved.
4. Start with D6, D8 and D11 grounded and D2–D5 open. Briefly ground D10 to arm. Turn Let-up OPEN. Its LabVIEW lamp goes red and the Uno's **L** LED lights when the opening is granted. With Let-up still OPEN, turn Roughing OPEN to trip the mutual exclusion. The two selector-derived lamps stay red, the **L** LED goes out, and the panel lists the conflicting requests and inhibited outputs.
5. To test the Turbo or Cryo lamp independently of its toggle, ground A2, arm, and request OPEN on D4 or D5. Move the corresponding feedback jumper from CLOSED to OPEN within eight seconds. The gate lamp follows that feedback jumper. On closing, move the jumper back to CLOSED. After a fault, return the requests and feedback to CLOSED, correct the cause, then press and release D10 once to acknowledge and again to arm.

Press **Ctrl+C** in the launcher to release the COM port. The bench uses its own pressure scale, timers and one-pump-at-a-time configuration. This exercises the controller and its display. Actual chamber pressure, the field wiring and Opta hardware still require commissioning.

## Operating logic

The following maintained-selector description applies to the original console and the Uno bench. For the spring-return controller, see [the v2 operating controls](offline/README.md#version-2) and [the spring-return design](../development/05-rules.md#spring-return-controller).

The physical MANUAL/OFF/AUTO selector chooses the source of requests. A fresh ARM edge with neutral requests and closed valves arms the controller. With closure, pressure and roughing permits satisfied, PUMPDOWN can start the automatic sequence from armed MANUAL or AUTO. Manual OPEN requests while the sequence owns the valves abort it and latch a conflict. CLOSE/STOP takes priority. Changing mode cancels openings. After a protective trip, return requests to neutral, correct the failing conditions and close the gates. One ARM/RESET press acknowledges the latch and a subsequent press arms the system. Holding a selector through recovery cannot restart motion. See the [operating design](../development/05-rules.md) for the complete sequence rules.

| Opening | Required conditions in addition to healthy common interlocks |
|---|---|
| Roughing | Let-up closed, no vent opening request, roughing ready and an approved pump-path combination |
| Let-up | No pump opening request, Roughing switch CLOSED, Turbo and Cryo physically CLOSED, hot filaments OFF and vent process permission |
| Turbo | Let-up closed, approved pump-path combination, fresh chamber pressure within the turbo limits, turbo at speed and backing ready |
| Cryo | Let-up closed, approved pump-path combination, fresh chamber pressure within the cryo limits and cryopump cold/ready |

The provisional closure condition for Roughing and Let-up requires a CLOSE selection, a de-energized opening output and the configured closing interval. The controller waits for the interval at startup and after panel I/O recovery before arming. It counts the Roughing path and any incompletely closed gate when checking a change of pump path. Field release requires validating closure against the actual plumbing. LabVIEW shows current and latched causes and evaluates the same rules in **Vacuum permissions.vi**.

Automatic pumpdown uses Roughing, then Turbo, then Cryo. Cryo opens after cold-ready and low-pressure qualification and Turbo CLOSED feedback. The Hornet IG starts automatically in the high-vacuum sequence once the designated CG qualifies. Vent cancels pump openings and IG enable, waits for isolation and filament-OFF proof, then opens Let-up to the vent-complete pressure. Pressure limits, dwell, travel times, deadlines and pump combinations are installation settings. [Operating rules and pressure sources](../development/05-rules.md)

## Replacement wiring and field release

The table lists the current terminal assignments and the original maintained-selector inputs. The replacement faceplate uses the spring-return controls below and a Widgetlords VP-EC-RDU-MINI 20 × 4 character display. Verify terminal identity, polarity and actuator response before enabling an input or output group. [Installation settings](firmware/OptaTelemetry/Installation.h)

| Terminals | Assignment |
|---|---|
| Opta I1–I4 | Cryo CLOSED, Cryo OPEN, Turbo CLOSED, Turbo OPEN |
| Opta I5–I7 | Turbo at speed, backing ready, vent process safe |
| Opta I8 | Proposed local momentary IG on/off request |
| D1608S I1–I4 | Roughing, Let-up, Turbo, Cryo manual OPEN requests |
| D1608S I5–I10 | MANUAL and AUTO mode contacts, blue ARM/RESET, red NC CLOSE/STOP healthy, white PUMPDOWN and yellow VENT START |
| D1608S I11–I16 | Air OK, roughing ready, cryo ready, filament OFF, lab enable, coil-feed inhibit feedback |
| Base relays 1–4 | Roughing, Let-up, Turbo and Cryo opening outputs, respectively |
| D1608S Q1 | Switch the external 24 V supply to the red fault lamp when a fault is latched, once the lamp's wiring is verified |
| E2 mechanical Q3 | Proposed isolated, de-energize-to-OFF Hornet digital IG enable. Verify its fail response and keep the independent inhibit in the enable path |
| Protected 24 V control rail | Green control-power lamp |
| Opta RS-485 | Hornet gauge. Bench-qualify the LCD addressing, bus isolation and gauge coexistence before adding display writes |

The as-delivered sketch holds actuator commands inhibited. The actuator adapter supports verified maintained, energized-to-open equipment with the established de-energized close response. Field confirmation includes the independent inhibit, input polarity, closing behavior after power or air loss, actual pump routing, qualified pressure/readiness interfaces, limits and travel times. The locally mounted LCD still needs its RS-485 write integration and an on-bench check. The Opta owns the opening permits.

The numerical process settings remain unset. Commission the Hornet's firmware and Torr mode, identify which CG measures the chamber, prove the CG/IG overlap and IG ON/OFF replies, and qualify the 100 µA digital input mode and de-energized response before enabling control. The installed 3351-100 firmware has bench CG evidence. The IG interface and thresholds still require rack acceptance. [Configuration record](../development/interfaces/configuration-record.json), [bench field record](../development/bench-prep/06-field-holds.md)

### Spring-return panel

The Opta reads separate OPEN and CLOSE contacts from four **(ON)-OFF-(ON)** switches. Its operating controls are the **Normal / Maintenance** key, **Arm / Reset**, **Close / Stop**, **Pumpdown**, **IG On / Off** and the momentary valve switches. In Normal, **Let-up OPEN** starts a guarded vent. The Opta can read a second digital expansion at inputs 25–40. Assign unique verified terminals to `selectorClose`, `normalContact`, and `maintenanceContact`, and configure `modeIsolationMs` for all CLOSED and filament-OFF proofs to arrive. [Installation settings](firmware/OptaTelemetry/Installation.h)

**Maintenance** supports pumpdown, guarded vent and manual takeover. Manual valve commands can operate any combination. Tap **Let-up OPEN** and release before five seconds to open only Let-up after filament OFF is proved. Hold OPEN for five seconds to request a guarded vent. The Opta times the sustained OPEN input from the spring-return switch. The other valve commands remain in effect during a manual Let-up opening. A mode transition drops all valve openings and the IG enable, waits for physical gate CLOSED feedback, qualified Roughing/Let-up close intervals and filament-OFF proof, then requires a fresh **Arm / Reset** press. A single press also clears a recovered trip and arms the rack when closure and the other arm conditions pass. [Controller design](../development/05-rules.md#spring-return-controller)

Dry and oil-sealed Roughing use the same interlock in Normal and in automatic sequences. The chamber Roughing valve must be isolated before either high-vacuum gate opens, and a Roughing opening requires both gates CLOSED. Roughing closure uses the de-energized opening output and verified mechanical closing interval. The Turbo's required backing path stays available independently of the chamber Roughing valve. Confirm the plumbing and backing-ready signal if the same pump serves both paths. Use `allowedPumpMasks` for independently qualified combinations and configure `autoTurboCrossoverTorr` and the gate pressure limits from the rack's field record. [Pump and plumbing record](../development/07-machines.md), [Varian Turbo-V 250 manual](https://www.idealvac.com/files/manualsII/Varian_V250_Turbo_Pump.pdf)

### Hornet IG control

InstruTech specifies a 100 µA IG range up to **50 mTorr** and a factory overpressure shutoff of **1 mTorr** at 4 mA. These limits describe the instrument. The offline chamber uses **1 mTorr to start** and **2 mTorr to stop** in a 100 µA profile. Qualify the chamber CG, its usable floor and the actual settings before releasing the function. The Opta requires a fresh, valid chamber CG, full status, a 100 µA setting and a compatible reported overpressure limit. The manual button can inhibit automatic re-start until the operator enables it again. A gauge fault or loss of safety feedback removes enable. A failed start or gauge fault requires a new IG request after recovery. [IGM402 datasheet](https://www.instrutechinc.com/media/15/download/IGM402%20Hornet%20Hot%20Cathode_Data_Sheet.pdf?v=1), [IGM402 manual, §§ 5.7 and 8.2](https://www.instrutechinc.com/media/16/download/IGM402%20Hornet%20Hot%20Cathode_User%20Manual.pdf?v=1)

The Opta polls pressures, both control-status bytes (`0x1C`), emission, filament selection and 100 µA overpressure over read-only RS-485. The IG enable uses the isolated Q3 digital path and filament OFF proof uses `filamentOff` plus fresh Hornet feedback. Verify `hornetStatusVerified` against the installed module, retain the hardwired OFF path and verify that the emission input is fixed at 100 µA. Gauge readings and warnings outside the documented binary fields are available at the Hornet itself. [IGM402 manual, §§ 3.3.2 and 8.2](https://www.instrutechinc.com/media/16/download/IGM402%20Hornet%20Hot%20Cathode_User%20Manual.pdf?v=1)

### Turbo drive and Cryo regeneration

The faceplate reserves a removable blank for the eventual Turbo drive adapter. Keep motor start, stop, speed and fault control at the drive. The Opta uses the isolated at-speed and backing-ready signals to permit the Turbo chamber gate. Match any future remote adapter to the installed controller's pinout, signal ratings and command priority. The Varian Turbo-V 250 and Agilent TwisTorr 305 FS expose different remote interfaces. [Replacement faceplate](MAIZE_Front_Panel_Opta.svg), [Varian Turbo-V 250 controller](https://www.idealvac.com/files/manualsII/Varian_V250_Controller.pdf), [Agilent TwisTorr 305 FS Remote Controller](https://www.agilent.com/cs/library/usermanuals/public/TwisTorr%20305%20FS%20Remote%20Controller.pdf#page=184)

For Cryo regeneration, pause chamber operation and verify the chamber valves CLOSED and the filament OFF. Use the installed Cryo pump's approved pump-side purge, relief and roughing arrangement. Reestablish pump readiness and normal process routing before arming. [CTI Cryo-Torr installation and service manual, § 6](https://www.artisantg.com/info/Brooks_CTI_Cryogenics_Cryo_Torr_7_Manual_2020221121146.pdf#page=41)

### Opta WiFi clock

The Opta WiFi (AFX00002) has an onboard RTC with typical backup retention of about 10 days at 25°C. The firmware converts UTC to fixed EST (UTC−05:00) and triggers the 21:00 cutoff locally. Once set, timekeeping and cutoff work with the board powered and its network disconnected. After a longer outage the clock can need resynchronization. With no usable time, the controller isolates Cryo in automatic operation and continues on Turbo when its permits are healthy. [Arduino Opta WiFi specifications](https://store.arduino.cc/products/opta-wifi), [Arduino Opta datasheet](https://docs.arduino.cc/resources/datasheets/AFX00001-AFX00002-AFX00003-datasheet.pdf)

Set `timeServer` to the site's NTP server for automatic UTC sync at startup and every 30 minutes after a successful reply. A blank `timeWifiSsid` uses the Opta's Ethernet interface. For a WPA2-Personal network, fill in `timeWifiSsid` and `timeWifiPassphrase` in the site configuration. The background service retries failed syncs each minute. To set time locally while the spring-return controller is disarmed, send `TIME <Unix seconds in UTC>` with a newline in USB Serial Monitor. The command below reports the Opta's clock and history status. Verify both with a power cycle that removes cabinet power and USB power. [Arduino RTC and NTP example](https://docs.arduino.cc/tutorials/opta/user-manual#real-time-clock-rtc)

### Supply and coil protection

The proposed 120 V Humphrey coil feed uses a supplemental **1 A, 250 VAC, time-delay ceramic 5 × 20 mm fuse** on its line conductor, with the independent lab inhibit in series. Buy one working fuse and one spare plus one holder if the cabinet lacks them. The existing fuse specification is Littelfuse 0215001.MXP. The [0215001.HXP](https://www.tme.com/us/en-us/details/0215001.hxp/fuses-5x20mm-time-lag/littelfuse/) is the same electrical rating in a different package quantity. The planned internal holder is the [01500274Z](https://www.tme.com/us/en-us/details/01500274z/fuseholders-for-cable/littelfuse/). Check coil inrush, wire sizes, available fault current and upstream branch protection against the lab's cabinet drawing.

The [HDR-60-24](https://www.meanwell.com/Upload/PDF/HDR-60/HDR-60-SPEC.PDF) has a separate AC input feed with its own protection sizing. Mean Well specifies 30 A typical cold-start inrush at 115 VAC. Size the 24 V outgoing protection against the installed wiring and loads and verify that a branch fault clears with the supply's current limiting. The NC **CLOSE/STOP** contact goes to the controller as an operating stop. The independent lab inhibit removes the coil feed directly.

### Closure on loss of power or air

The outage design is closure-only. The spring-return panel contacts and Opta need power to issue powered commands. With control or coil power absent, the actuators must close through their verified de-energized hardware behavior. A single-solenoid spring-return pilot may direct retained air to close a double-acting valve. A latching pilot can instead hold the last position. A spring-return pilot alone cannot close a cylinder that has lost the air it needs. Match the de-energized ports, actuator and valve differential rating on each installed assembly. Where closure depends on stored air, qualify the isolated reserve for all simultaneous closures at the minimum available pressure. [Humphrey pilot specifications](https://www.humphrey-products.com/products/root/t0624e11205060), [VAT example of standard and latching pilot behavior](https://www.vatgroup.com/uploads/downloads/file/108_UHV_Gate_Valve_10838_UE44_Manual-278727eb.pdf#page=6)

On an isolated bench fixture, test coil-only power loss, control-only loss, complete outage, air loss and combined power and air loss. Record each valve's actual final position and closing time and prove the IG turns off. Verify that restoring utilities leaves all opening relays off until a fresh Arm press, including with an OPEN request held during restart. The existing record has one approximately 6.8 s coil-off closure and intermittent CLOSED feedback. The other outage cases and mechanical closure guarantees require field verification. [MAIZE field hold record](../development/bench-prep/06-field-holds.md)

## Ethernet and records

The matching Opta firmware and [Opta.address](Opta.address) use **192.168.10.42** on the proposed local Ethernet segment. Set the PC-side address file to the actual controller address when installed. The native VI invokes the supplied Windows helper **MAIZE.Telemetry.exe** from its own directory. The application uses read-only UDP on port **44820**. No Opta-specific LabVIEW driver is needed.

MAIZE5 reports rack mode, isolation status, refused requests and Hornet diagnostics along with the MAIZE4 CG1, CG2 and IG readings. The helper supports MAIZE4, MAIZE3 and the Uno bench. A timeout, stalled sample or rejected packet clears the display. Daily CSV files under **%LOCALAPPDATA%\MAIZE Vacuum\Logs** record the selected pressure and controller sample. An acquisition failure records empty measurements. The controller enforces interlocks independently of recording.

The Opta retains the five most recent events, including Hornet faults, and the operator's IG OFF selection in `maize-faults-v2.bin` on QSPI partition 4 when it has a usable LittleFS volume. The firmware imports the previous history file and uses a background write to replace the last committed snapshot. A flash error keeps the active history in RAM and appears in diagnostics. From a service PC on the Opta's network, run `powershell -File .\labview\Read-OptaFaults.ps1` for the clock, storage status, timestamps and causes. Add `-Address <Opta IP>` to override `Opta.address`. [Arduino Opta flash partition map](https://docs.arduino.cc/tutorials/opta/memory-partitioning/), [LittleFS file guarantees](https://github.com/littlefs-project/littlefs/blob/master/README.md)

## Build and verification

- The project contains all four editable VIs. The shipped binaries run directly in desktop LabVIEW. Edit the block diagrams with **Ctrl+E**. If the shared permission source changes, rebuild the matching Formula Node before deploying the pair.
- The firmware entry point is [OptaTelemetry.ino](firmware/OptaTelemetry/OptaTelemetry.ino). It builds for `arduino:mbed_opta:opta` with Arduino Mbed OS Opta Boards 4.6.0, Arduino Opta Blueprint 0.2.9 and ArduinoRS485 1.1.1. Compiling the sketch leaves the connected hardware untouched.
- From this folder, build the helper with the .NET Framework C# compiler using `csc /nologo /target:winexe /optimize+ /out:MAIZE.Telemetry.exe Telemetry.cs`. Run `python verify.py` with `CXX` set to a C++14 compiler. Verification runs the controller source and a temporary loopback transport test. Test installation values exist only in the temporary build.
- [build_panel.py](build_panel.py) is the optional source generator. Set `LABVIEW_ROOT` to the installed LabVIEW directory and `AIXML_PYLABVIEW` to the composer's `scripts/aixml-pylabview` directory. The generator used for these files is [labview-mcp revision 6374683](https://github.com/Zuehlke/labview-mcp/tree/63746832b66f9e18b9b12ebaf8fefd7b461e7c18).

The desktop acceptance check exercised the native panel with valid Ethernet frames, rejected openings and a disconnected controller. The firmware and controller regressions were built locally. Physical valve response, installed wiring and pressure thresholds still require commissioning on MAIZE.
