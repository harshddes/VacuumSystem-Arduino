# Controller behavior and sequence design

Revision 2026-10-09 • Phase 1 code supplied; Phases 2–5 implementation follows their verified interfaces

The [requirements and verification phases](01-plan.md) define acceptance. The current MAIZE [controller](../labview/firmware/OptaTelemetry/Controller.h) and [permission rules](../labview/firmware/OptaTelemetry/PermissionRules.h) implement the operating logic below. The [LabVIEW project guide](../labview/README.md) records the panel, wiring and remaining field qualifications.

## Permission rules

| Request | Required conditions |
|---|---|
| Cryo OPEN | Armed; no vent request; vent proven closed; chamber pressure valid/fresh and below reviewed cryo limit; cryopump cold/ready; valve diagnostics healthy |
| Vent OPEN | Armed; no pump opening request; every chamber pump isolation valve physically closed; hot filaments proven OFF; valve diagnostics healthy |
| Rough OPEN | Armed; no vent request; vent proven closed; roughing pump ready; valve diagnostics healthy |
| Turbo OPEN, if installed | Armed; no vent request; vent closed; chamber pressure permission; turbo ready/full speed; backing ready; healthy valve/controller feedback |

Other simultaneous pump openings, shared rough/backing routing and regeneration states must be decided from the actual plumbing. Do not invent a universal rule allowing every combination. The cryopump does not use a turbo-style continuous backing connection.

The Phase 1 simulation implements the cryo/vent subset only. `OTHER PUMP PATHS CLOSED` is one fake flag; the final system uses individual path proofs. `FILAMENT OFF / PROCESS SAFE` is also fake until a verified field status input exists.

## Request, command and position are different

- **Request:** what the operator or sequence wants.
- **Command:** what the interlock currently permits the driver to do.
- **Position:** what the physical sensor reports.

Report all three. Removing OPEN does not prove CLOSED. A maintained switch left ON after a fault must not reopen a gate. Require request release, deliberate re-arm and a fresh request. A pulse-operated actuator needs a command adapter distinct from a maintained-output actuator.

## Control modes

OFF inhibits openings and requests closure through the verified close mechanism. MANUAL accepts panel requests. AUTO accepts sequence requests. Both use the same permission function. CLOSE has priority over OPEN in every mode. Mode changes cancel pending opening requests and sequences; require neutral requests and deliberate re-arm for a new run.

An armed operator in MANUAL or AUTO can press PUMPDOWN with all requests at CLOSE, all opening commands off, closure checks satisfied, qualified pressure and a roughing permit. The press starts the automatic sequence and gives it valve authority while the physical mode selector stays in its current position. A refused start is not queued. Press PUMPDOWN again after correcting its prerequisites. VENT START is available in AUTO or while an automatic sequence owns the valves.

A manual OPEN request during a sequence aborts it, removes every opening command and latches a conflict. The request has no opening authority. Gate closure is confirmed by the CLOSED end switches after travel. Return the manual selectors to CLOSE, acknowledge the fault, and re-arm before making another request.

Final controls: MANUAL/OFF/AUTO selector, ARM/RESET, CLOSE/STOP, and sequence START buttons. Determine contact types and electrical interfaces during panel design. Initial Phase 1 needs only its three buttons.

## Fault behavior

On a relevant loss of permission, cancel the sequence, inhibit openings, issue the defined closing commands, and latch a fault. Show the failed input and actual valve positions. If a gate cannot prove closed, do not vent. Pressure/display/laptop communication faults are distinguished: a lost display must not disable local checks; a lost pressure source must invalidate its permission.

A known operator CLOSE/STOP request takes priority in every state. It drops opening commands in the current controller scan, cancels the sequence, and leaves the controller disarmed. The closing checks still run, and a missed close deadline or a genuine input fault still latches a fault. The offline button supplies a known operator request. The field design uses one normally closed stop contact, whose open state can represent a press or a failure of that circuit. Either inhibits openings and requires verified recovery.

Position contradictions, travel timeout, poor actuation pressure, cryo warming, pump readiness loss, processor/output communication loss and brownout each need a recorded response and measured timing. Do not claim that every actuator closes merely because an electrical output goes LOW.

## Pressure limits and evidence

Edwards rates the Cryo-Torr 8 crossover gas load at **150 Torr·L**. Divide that rating by the connected chamber volume in liters for the gas-load ceiling in Torr. Set opening pressure below that ceiling with a reviewed margin, within the gate's allowable differential, and with the pump cold, prepared, and ready for the process gas. [Edwards Cryo-Torr specifications](https://www.edwardsvacuum.com/en-us/semiconductor/our-products/cryo-torr-cryopumps)

For the reported Varian Turbo-V 250, review the manufacturer's inlet-pressure and throughput curves against the installed cooling, backing pump and gas load. The roughing cutoff must be reachable on the installed roughing path and below the qualified Turbo entry limit. The controller also requires at-speed and backing-ready proofs. [Varian Turbo-V 250 instruction manual, technical information](https://www.idealvac.com/files/manualsII/Varian_V250_Turbo_Pump.pdf)

The Hornet supports two convection channels and an independent ion gauge. The CVG101 nominal span is **1 × 10⁻⁴ to 1,000 Torr**, with 0.1 mTorr resolution below 1 mTorr. Qualify the actual chamber channel and its usable floor. The Hornet's 100 µA range extends to **5 × 10⁻² Torr** and its 4 mA turn-off point is **1 × 10⁻³ Torr**. The proposed digital IG control uses a verified 100 µA configuration, a fresh convection reading for entry and its own lower turn-on/turn-off settings. [InstruTech CVG101 manual](https://www.instrutechinc.com/media/24/download/CVG101%20Worker%20Bee%E2%84%A2%20Convection%20Manual.pdf?v=1), [InstruTech IGM402 manual, §§5.8.2 and 5.9](https://www.instrutechinc.com/media/16/download/IGM402%20Hornet%20Hot%20Cathode_User%20Manual.pdf?v=1)

The offline exercise uses **2 × 10⁻² Torr** for roughing crossover, **1 × 10⁻³ Torr** for IG start and **1 × 10⁻⁴ Torr** for Cryo entry. The [configuration record](interfaces/configuration-record.json) leaves the site settings open. The live firmware requires measured or qualified values and verified hardware before arming.

## Phase 5 state machine

```mermaid
stateDiagram-v2
    [*] --> Disarmed
    Disarmed --> Armed: Neutral requests and re-arm
    Armed --> Roughing: Pumpdown start and permissions
    Roughing --> Isolating: Crossover reached
    Isolating --> TurboPumping: Rough closed and Turbo pressure, speed and backing permits
    TurboPumping --> IsolatingTurbo: Turbo open, Cryo ready and Cryo entry pressure qualified
    IsolatingTurbo --> CryoPumping: Turbo closed and Cryo permissions still valid
    TurboPumping --> VentPreparation: Vent sequence requested
    CryoPumping --> VentPreparation: Vent sequence requested
    Armed --> VentPreparation: Vent sequence requested
    VentPreparation --> Venting: Pump paths closed and filaments off
    Venting --> Armed: Vent complete and vent closed
    Roughing --> Fault: Timeout or permission loss
    Isolating --> Fault: Timeout or bad proof
    TurboPumping --> Fault: Permission loss or takeover deadline
    IsolatingTurbo --> Fault: Failed closure or crossover deadline
    CryoPumping --> Fault: Permission loss
    VentPreparation --> Fault: Timeout or bad proof
    Venting --> Fault: Permission loss
    Armed --> Fault: Conflicting requests
    Fault --> Disarmed: Requests neutral and fault acknowledged
```

The diagram shows the active sequence stages. OFF and CLOSE/STOP can interrupt every stage. Opening commands drop immediately, and closure proof follows the actual actuator response. A closure failure latches Fault.

### Pumpdown

Check Let-up closed, verify roughing readiness and open Roughing. At crossover close Roughing and complete its closure check. Open Turbo after the pressure, at-speed and backing permits pass. Once Turbo is open, the cold-ready Cryo and its qualified entry pressure allow the controller to command Turbo closed. Open Cryo only after Turbo physically proves CLOSED and the Cryo permits still pass. The controller supervises Cryo as the sole chamber pump path in the final stage. Pump motors and the cryogenic compressor use their existing controllers.

During high vacuum the IG starts automatically once the chamber CG reads within its configured start limit. The IG button can turn the filament off for the current cycle or request it on using the same interlocks. After ON feedback arrives, qualified IG pressure can supply the Cryo crossover. Vent, STOP, pressure loss and control faults remove the IG enable. Venting requires independent filament-OFF permission and, when the Hornet enable is commissioned, fresh Hornet OFF feedback.

### Vent

Cancel pump opening requests → turn off hot filaments by the validated control path and verify OFF → close all chamber pump paths → wait for individual CLOSED proofs within their travel limits → open metered vent → stop at the reviewed vent-complete criterion → close vent and prove closure. Never open vent on a timer alone while CLOSED proof is absent.

Use nonblocking state-machine timers, not long `delay()` calls. Continue evaluating CLOSE, faults and sensor freshness in every state. Include maximum roughdown, motion and vent times, but set them only from measured behavior.

## Future firmware structure

`input adapters → normalized snapshot → requests/mode → permission evaluator → sequence state machine → actuator adapters`

One output arbiter combines CLOSE priority, permissions and independent opening enable. USB logging receives a bounded snapshot; printing must not block control. For Uno memory limits, use fixed buffers, bounded parsing and measured timing. Leave an I/O and power budget before selecting expanders. The [field register](interfaces/field-io-register.csv) is the starting point, not a finalized allocation of every Uno pin.
