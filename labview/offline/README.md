# MAIZE offline console

## Version 2

Open **MAIZE Offline.lvproj**, open **MAIZE Offline Console v2.vi**, then press **Ctrl+R**. Each valve has a pair of momentary **OPEN** and **CLOSE** buttons. Both return to neutral after each press. The controller holds a granted manual opening until **CLOSE**, a stop, a vent request, or an interlock clears it. The lamps show the resulting command or gate position.

1. The model starts **Disarmed** with all valves closed. After the startup closing interval, press **Arm / Reset**. **Armed** accepts manual requests and **Pumpdown** starts automatic operation. In Normal, manual Turbo and Cryo openings are permitted at or below **500 mTorr** and **80 mTorr**, respectively, with pressure dwell, pump readiness and the other interlocks satisfied.
2. At or below **100 mTorr**, pumpdown closes the chamber Roughing valve and waits for its closing interval. Turbo opens once pressure and readiness still permit it. Cryo can join Turbo once qualified. Normal manual operation and automatic sequences require Roughing to be isolated from both gates. **Test condition** is for offline fault injection.
3. **Rack selector** starts at **Normal**. Both **Normal** and **Maintenance** allow Pumpdown and guarded vent. In Maintenance, a manual valve command takes over from either sequence and keeps the other valve commands. The four valves can be opened in any combination. **Close / Stop** cancels the run and drops all valve opening commands.
4. **Clock (EST)** reads the laptop's current time in fixed EST (UTC−05:00). At **21:00 EST**, including the next day on a continuing run, the controller closes Cryo and keeps Turbo pumping. An automatic run started after 21:00 EST holds Cryo closed. If trustworthy time is unavailable, automatic Cryo stays isolated. A fresh manual Cryo request can open it when all permits pass.
5. In **Normal**, **Let-up OPEN** starts the guarded vent. In **Maintenance**, tap **Let-up OPEN** and release before five seconds to open only Let-up. Hold it for five seconds to start the guarded vent. Let-up holds its previous command during timing. A guarded vent drops pump-valve commands, waits for the paths to close and the filament to prove OFF, and opens Let-up when the vent conditions pass. A completed vent returns to **Armed**. In Maintenance, a direct opening waits for filament OFF and leaves the other valve commands in effect.

After a stop, trip, or mode change, the panel shows **Disarmed** with the reason. Correct any interlock, wait for the valves to close, release the switches, and press **Arm / Reset** once. That press clears the latch and arms the controller with the opening outputs off. **Control power lost** tests software recovery and the fresh Arm requirement.

**Operator guidance** keeps a refused command visible after the switch returns to center. **Last 5 faults** retains refused commands, trips and Hornet warnings through reset and re-arm. **End session** clears the offline run and its history. **Hornet diagnostics** and the test conditions for overpressure, filament failure and status loss exercise the same IG protections as the Opta.

The IG starts after the chamber CG qualifies at or below **1 mTorr** in armed operation, whether the valves were opened manually or by Pumpdown. **IG On / Off** keeps it off until an eligible operator request turns it back on. The IG can remain on through an ordinary valve stop while its own permits stay healthy. Venting, a mode change, pressure at or above **2 mTorr** and lost safety feedback remove enable. These settings are for the offline model. [Operating design and live qualification](../../development/05-rules.md)

## Original console

Open **MAIZE Offline.lvproj**, open **MAIZE Offline Console.vi**, then press **Ctrl+R**. The Windows helper runs the simulator with USB and Ethernet disconnected. The four maintained requests are arranged Roughing, Let-up, Turbo and Cryo. The mode selector starts at OFF on a fresh open. Blue is **Arm / Reset**, white is **Pumpdown**, yellow is **Vent Start**, and red is **Close / Stop**.

A fresh model starts disarmed at a simulated 760 Torr. Leave all requests at CLOSE and allow the startup closing interval to finish before arming. The switch color shows the maintained request. Each lamp shows whether the command was granted or, for the two gates, the modeled position.

### Try it

1. In **MANUAL**, press **Arm / Reset** with the four requests at CLOSE. Click **Let-up OPEN**, then close it. The lamp follows the opening output. To test mutual exclusion, request Roughing with Let-up still selected. Both opening commands drop and the fault latches. Return all requests to CLOSE, wait for the closing interval, acknowledge with **Arm / Reset**, then press it again to arm.
2. For a manual Turbo test, rough the chamber below 0.03 Torr, close Roughing, wait for its 1.6-second closing interval and request Turbo. At 0.001 Torr or below, press **IG On / Off** to request the ion gauge. The lamp lights when the model confirms emission. To test a manual Cryo handoff, wait for IG pressure below 0.0001 Torr, close Turbo and wait for its green lamp, then request Cryo.
3. From armed **MANUAL** or **AUTO**, close every valve and press **Pumpdown**. If the panel says to wait for closure, let the valves settle and press again. A MANUAL start displays **MANUAL / AUTO** while the sequence owns the outputs. Roughing runs to 0.02 Torr and closes. Turbo opens after the roughing closure check and continues pumping while IG starts automatically at 0.001 Torr. With Cryo ready and pressure below 0.0001 Torr, Turbo closes. Cryo opens after Turbo proves closed and completes pumpdown. **Vent Start** waits for the closed pump paths and OFF filament feedback before opening Let-up.
4. **Close / Stop** immediately cancels either sequence or any manual opening command. The panel shows **Stopped by operator**. Gate lamps reach CLOSED when the closing feedback arrives. A missed close deadline still faults. Return all requests to CLOSE and arm before starting again.
5. A manual OPEN request during an automatic sequence aborts it, removes all opening commands and latches a conflict. Use **Test condition** to exercise real fault paths in the model. **Panel inputs lost** clears the mode and request indications and latches a fault if the controller was armed. Select **Normal** to restore the inputs. **End session** stops the model.

The **CG pressure** display alternates CG1 and CG2 about every 1.4 seconds. The modeled CG floor is 0.001 Torr. Select **CG1 disconnected** or **CG2 disconnected** under **Test condition** to see **NO CG1** or **NO CG2**. The **IG pressure** display shows OFF, Starting or a reading. The simulated filament startup takes eight seconds. **IG On / Off** can disable the filament for the rest of an automatic cycle or request a guarded restart.

Roughing and Let-up show green for CLOSE CMD and red for OPEN CMD. Turbo and Cryo show modeled feedback in green for CLOSED and red for OPEN. Unknown, travel and conflicting feedback appear gray. **Opening outputs** shows the controller's decision. Model pressures, timings and pump combinations are exercise values. [Operating design and live qualification](../../development/05-rules.md)

## Build

The Windows helper ships beside the VI. The project references the shared permission and fault-message VIs one directory up. To rebuild the helper from the repository root with Zig and PowerShell, run `zig c++ -std=c++17 -O2 -s "-Wl,--subsystem,windows" labview/offline/OfflineController.cpp -o labview/offline/MAIZE.Offline.exe`. Run `python labview/offline/verify.py` to test the helper. On other hosts, build a native C++17 executable and pass its path as the first argument to `verify.py`. To regenerate the VIs, use the [LabVIEW build instructions](../README.md) and run `python labview/build_panel.py --offline`.

For v2, add `-DMAIZE_OFFLINE_V2` to the compiler command and write the executable to `labview/offline/MAIZE.Offline.v2.exe`. Run `python labview/offline/verify.py --v2` and regenerate the v2 VIs with `python labview/build_panel.py --offline-v2`.
