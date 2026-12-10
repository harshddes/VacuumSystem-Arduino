"""Exercise the shipped model through the same pipe protocol used by the VI."""
from pathlib import Path
from datetime import datetime, timedelta, timezone
import subprocess
import sys

args = sys.argv[1:]
v2 = args[:1] == ["--v2"]
args = args[1:] if v2 else args
EXE = Path(args[0]).resolve() if args else Path(__file__).with_name("MAIZE.Offline.v2.exe" if v2 else "MAIZE.Offline.exe")
EST = timezone(timedelta(hours=-5))
EVENING = datetime(2026, 12, 9, 20, 45, tzinfo=EST)


class Session:
    def __init__(self, clock=EVENING, mode=None):
        self.state = ""
        self.clock = clock
        self.mode = (0 if v2 else 1) if mode is None else mode
        self.input_time = 0

    def scan(self, requests=0, mode=None, fault=0, contact=None, elapsed=200):
        command = [str(EXE)]
        if v2 and self.clock is not None:
            command.append(f"--test-utc={int(self.clock.timestamp())}")
        selected = self.mode if mode is None else mode
        if v2:
            if contact is None:
                contact = 1 if requests & 2 else 2
            requests &= ~2
            self.input_time = (self.input_time + elapsed) & 0xffffffff
            settings = f"{requests} {selected} {fault} {contact} {self.input_time}"
        else:
            settings = f"{requests} {selected} {fault}"
        result = subprocess.run(command, input=f"{settings} {self.state}",
                                text=True, capture_output=True, check=True, timeout=5)
        row = result.stdout.strip().split("|")
        assert len(row) == (35 if v2 else 20) and row[11] == "1", row
        self.state = row[0]
        return row

    def arm(self, mode=None):
        for _ in range(9):
            self.scan(mode=mode)
        row = self.scan(16, mode)
        self.scan(mode=mode)
        return row


def lamp_state(row, valve):
    return (int(row[15]) >> (2 * valve)) & 3


def verify_v2():
    rough_open, vent_open, turbo_open, cryo_open = 1, 2, 4, 8
    rough_close, vent_close, turbo_close, cryo_close = 1 << 9, 1 << 10, 1 << 11, 1 << 12
    pumpdown, stop, ig_toggle = 32, 128, 256
    turbo_pressure, cryo_pressure, path_conflict = 1 << 23, 1 << 22, 1 << 24
    arm_required = 1 << 30
    all_off = "All opening outputs off"

    def pressure(row):
        return float(row[3].split()[0])

    def wait_for(session, condition, limit, fault=0):
        for _ in range(limit):
            row = session.scan(fault=fault)
            if condition(row):
                return row
        raise AssertionError(row)

    before = datetime.now(EST)
    real_clock = Session(clock=None).scan()[20]
    after = datetime.now(EST)
    assert real_clock in {(before+timedelta(seconds=seconds)).strftime("%H:%M:%S EST")
                          for seconds in range(int((after.replace(microsecond=0)-before.replace(microsecond=0)).total_seconds())+1)}

    manual = Session()
    assert "Waiting for all valves CLOSED and filament OFF" in manual.scan()[1]
    row = wait_for(manual, lambda r: "press Arm / Reset to arm" in r[1], 12)
    assert row[2] == "Disarmed" and "press Arm / Reset to arm" in row[1]
    assert lamp_state(manual.scan(rough_open), 0) == 1
    row = manual.scan()
    assert row[31] == "0" and int(row[32]) == arm_required and "press Arm / Reset to arm" in row[1]
    assert manual.arm()[2] == "Armed"
    assert manual.scan()[32] == "0"
    assert lamp_state(manual.scan(rough_open), 0) == 2
    row = manual.scan(pumpdown)
    assert int(row[22]) == 1 << 31 and "Pumpdown" in row[21] and row[9] == "0"
    manual.scan()
    denials = [turbo_pressure|path_conflict, cryo_pressure|path_conflict] * 3
    for denied in denials:
        row = manual.scan(turbo_open if denied & turbo_pressure else cryo_open)
        assert int(row[31]) == denied and row[9] == "0"
        assert lamp_state(row, 0) == 2
        row = manual.scan()
        assert row[31] == "0" and int(row[32]) == int(row[22]) == denied and "REFUSED" in row[21]
    assert [int(row[i]) for i in range(22,31,2)] == list(reversed(denials[-5:]))
    wait_for(manual, lambda r: pressure(r) < 0.35, 100)
    manual_roughing = manual.state
    refused = manual.scan(turbo_open)
    assert int(refused[31]) == path_conflict and refused[12] == "Roughing OPEN command"
    assert manual.scan(rough_close)[12] == all_off
    assert int(manual.scan(turbo_open)[31]) == path_conflict  # Still in Roughing's closing interval.
    for _ in range(10):
        manual.scan()
    requested = manual.scan(turbo_open)
    assert 0.10 < pressure(requested) < 0.50 and requested[12] == "Turbo OPEN command" and requested[32] == "0"
    row = wait_for(manual, lambda r: lamp_state(r, 2) == 2, 6)
    assert row[9] == "0" and lamp_state(row, 0) == 1
    row = manual.scan(rough_open)
    assert int(row[31]) == path_conflict and row[12] == "Turbo OPEN command"
    assert manual.scan(turbo_close)[12] == all_off
    assert int(manual.scan(rough_open)[31]) == path_conflict  # Turbo has yet to prove CLOSED.
    wait_for(manual, lambda r: lamp_state(r, 2) == 1, 7)
    assert manual.scan(rough_open)[12] == "Roughing OPEN command"

    manual.state = manual_roughing
    row = manual.scan(vent_open)
    assert row[2] == "Armed / Preparing to vent" and row[12] == all_off
    row = wait_for(manual, lambda r: r[2] == "Armed / Venting", 14)
    assert lamp_state(row, 0) == 1 and lamp_state(row, 1) == 2
    assert manual.scan(vent_open)[2] == "Armed / Venting"  # A second tap leaves it running.
    row = manual.scan(vent_close)
    assert row[2] == "Disarmed" and "Stopped by operator" in row[1] and lamp_state(row, 1) == 1 and row[9] == "0"

    auto = Session()
    assert auto.arm()[2] == "Armed"
    row = auto.scan(pumpdown)
    assert row[2] == "Armed / Roughing" and row[20] == "20:45:00 EST"
    at_roughing = auto.state
    assert auto.scan(rough_open)[12] == "Roughing OPEN command"
    isolated = False
    for _ in range(260):
        row = auto.scan()
        assert row[9] == "0"
        if row[2] == "Armed / Isolating roughing path":
            assert row[12] == all_off
            isolated = True
        if "Turbo OPEN command" in row[12]:
            assert isolated and lamp_state(row, 0) == 1 and pressure(row) <= 0.10
        if lamp_state(row, 3) == 2 and row[18:20] == ["1", "ON"]:
            break
    assert isolated and row[2] == "Armed / High-vacuum hold"
    assert lamp_state(row, 2) == lamp_state(row, 3) == 2 and row[18:20] == ["1", "ON"]
    at_dual = auto.state

    row = auto.scan(cryo_close)
    assert row[2] == "Armed / High-vacuum hold" and row[12] == "Turbo OPEN command"
    row = wait_for(auto, lambda r: lamp_state(r, 3) == 1, 7)
    assert row[9] == "0" and lamp_state(row, 2) == 2
    assert auto.scan(cryo_open)[12] == "Turbo OPEN command, Cryo OPEN command"
    row = wait_for(auto, lambda r: lamp_state(r, 3) == 2, 7)
    row = auto.scan(rough_open)
    assert int(row[31]) == path_conflict and row[12] == "Turbo OPEN command, Cryo OPEN command" and row[9] == "0"
    assert int(auto.scan()[32]) == path_conflict

    auto.state = at_dual
    auto.clock = EVENING.replace(minute=59, second=59)
    before_cutoff = auto.scan()
    assert before_cutoff[20] == "20:59:59 EST"
    assert lamp_state(before_cutoff, 2) == lamp_state(before_cutoff, 3) == 2
    auto.clock += timedelta(seconds=1)
    at_cutoff = auto.scan()
    assert at_cutoff[20] == "21:00:00 EST" and at_cutoff[2] == "Armed / Turbo hold" and at_cutoff[12] == "Turbo OPEN command"
    row = wait_for(auto, lambda r: lamp_state(r, 3) == 1, 7)
    assert lamp_state(row, 2) == 2 and row[9] == "0"
    assert auto.scan(cryo_open)[12] == "Turbo OPEN command, Cryo OPEN command"
    assert lamp_state(wait_for(auto, lambda r: lamp_state(r, 3) == 2, 7), 2) == 2
    auto.clock += timedelta(days=1)
    assert auto.scan()[12] == "Turbo OPEN command"

    auto.state = at_dual
    auto.clock = EVENING
    row = auto.scan(fault=19)
    assert "clock is unavailable" in row[1] and row[12] == "Turbo OPEN command"
    assert wait_for(auto, lambda r: lamp_state(r, 3) == 1, 7, fault=19)[20] == "Clock unavailable"
    assert "after clock loss" in auto.scan()[1]

    evening = Session(clock=EVENING.replace(hour=21, minute=1))
    evening.state = at_roughing
    row = wait_for(evening, lambda r: r[2] == "Armed / Turbo hold", 150)
    assert row[12] == "Turbo OPEN command" and lamp_state(row, 3) == 1 and row[9] == "0"

    for request, fault, expected in ((stop, 0, 0), (0, 2, 1 << 1), (0, 13, 1 << 7)):
        auto.state = at_dual
        row = auto.scan(request, fault=fault)
        assert row[2] == "Disarmed" and int(row[9]) == expected
        for _ in range(10):
            row = auto.scan(fault=fault)
            assert row[18:20] == ["1", "ON"] and float(row[17].split()[0]) < 1e-4
        assert row[12] == all_off and lamp_state(row, 3) == 1
        assert lamp_state(row, 2) == (3 if fault==13 else 1)
        assert auto.scan(ig_toggle)[19] == "Turning OFF"

    auto.state = at_dual
    row=auto.scan(fault=2)
    assert row[2] == "Disarmed" and int(row[9]) & 2
    for _ in range(12):
        row = auto.scan()
    assert row[10] == "0" and "once to arm" in row[1]
    row = auto.scan(rough_open)
    assert int(row[31]) == arm_required and "once to arm" in auto.scan()[1]
    row = auto.arm()
    assert row[2] == "Armed" and row[9] == "0" and row[12] == all_off
    assert any("TRIP" in entry for entry in auto.scan()[21:31:2])
    row = auto.scan(pumpdown)
    assert row[2].startswith("Armed / ") and "Roughing OPEN command" not in row[12]
    row = wait_for(auto, lambda r: lamp_state(r, 2) == lamp_state(r, 3) == 2, 20)
    assert row[9] == "0"

    auto.state = at_dual
    for _ in range(7):
        row = auto.scan(fault=1)
        assert row[17] in ("Unavailable", "OFF")
    assert row[18:20] == ["0", "OFF - feedback lost"] and "Safety feedback lost" in row[21]

    for state in (at_roughing, at_dual):
        auto.state = state
        row = auto.scan(vent_open)
        assert row[2] == "Armed / Preparing to vent" and row[12] == all_off and row[9] == "0"
        vented = False
        for _ in range(65):
            row = auto.scan()
            assert row[9] == "0"
            if lamp_state(row, 1) == 2:
                assert row[18] == "0" and all(lamp_state(row, valve) == 1 for valve in (0, 2, 3))
                vented = True
            if row[2] == "Armed":
                break
        assert vented and row[2] == "Armed" and int(row[15]) == 85

    for request in (rough_open, pumpdown):
        auto.state = at_dual
        row = auto.scan(request | vent_open)
        assert row[2] == "Armed / Preparing to vent" and int(row[31]) == 1 << 14 and row[9] == "0"

    for fault, reason in ((11, 1 << 25), (7, 1 << 26)):
        auto.state = at_dual
        assert auto.scan(vent_open, fault=fault)[2] == "Armed / Preparing to vent"
        for _ in range(67):
            row = auto.scan(fault=fault)
            assert lamp_state(row, 1) == 1
            if int(row[9]) & reason:
                break
        assert int(row[9]) & reason

    # Automatic pumpdown runs in Maintenance. A manual request takes over and can
    # retain otherwise incompatible pump paths at pressures above their normal limits.
    maintenance = Session(mode=1)
    assert maintenance.arm()[33] == "Maintenance"
    assert maintenance.scan(ig_toggle)[19] == "OFF - pressure interlock"
    assert maintenance.scan(pumpdown)[2] == "Armed / Roughing"
    row = maintenance.scan(turbo_open | cryo_open, fault=5)
    assert row[2] == "Armed" and pressure(row)>0.5 and row[9:11] == ["0", "0"]
    assert row[12] == "Roughing OPEN command, Turbo OPEN command, Cryo OPEN command"
    row = maintenance.scan(contact=1)
    assert lamp_state(row,1)==1
    row = maintenance.scan(contact=0,elapsed=4999)
    assert row[2] == "Armed" and lamp_state(row,1)==1
    row = maintenance.scan(contact=2,elapsed=0)
    assert lamp_state(row,1)==2
    row = wait_for(maintenance, lambda r: int(r[15])==170, 8)
    assert int(row[7]) & 32 and row[9:11] == ["0", "0"]
    assert int(maintenance.scan(pumpdown)[31]) == 1 << 31
    all_open_state=maintenance.state

    # A single five-second hold changes to the guarded sequence even if all four
    # paths are open. Release of that press cannot create a manual Let-up request.
    assert lamp_state(maintenance.scan(contact=1),1)==2
    row = maintenance.scan(contact=0,elapsed=4999)
    assert row[2] == "Armed" and int(row[15])==170
    row = maintenance.scan(contact=0,elapsed=1)
    assert row[2] == "Armed / Preparing to vent" and row[12] == all_off and row[9:11] == ["0", "0"]
    assert maintenance.scan(contact=2)[12] == all_off
    row = wait_for(maintenance, lambda r: r[2]=="Armed", 24)
    assert int(row[15])==85 and row[9:11] == ["0", "0"]

    maintenance.scan(contact=1)
    row = maintenance.scan(stop,contact=0,elapsed=5000)
    assert row[2]=="Disarmed" and row[12]==all_off and "Stopped by operator" in row[1]
    assert maintenance.scan(16,contact=0)[2]=="Disarmed"
    assert maintenance.scan(contact=2)[12]==all_off
    assert maintenance.scan(16)[2]=="Armed"

    maintenance.state = at_dual
    row = maintenance.scan(16 | rough_open)
    assert row[12] == all_off and "Waiting for all valves CLOSED and filament OFF" in row[1]
    for _ in range(12):
        row = maintenance.scan(16)
    assert row[2] == "Disarmed" and int(row[15]) == 85 and row[18] == "0"
    assert maintenance.arm()[2] == "Armed"
    assert maintenance.scan(pumpdown)[2].startswith("Armed / ")
    wait_for(maintenance, lambda r: lamp_state(r, 3)==2, 20)
    row = maintenance.scan(cryo_close)
    assert row[2] == "Armed" and row[12] == "Turbo OPEN command"
    assert lamp_state(wait_for(maintenance, lambda r: lamp_state(r, 3)==1, 7), 2) == 2
    assert maintenance.scan(cryo_open)[12] == "Turbo OPEN command, Cryo OPEN command"
    saved_maintenance = maintenance.state
    maintenance.mode = 0
    row = maintenance.scan(pumpdown | 16)
    assert row[33] == "Normal" and row[12] == all_off and row[2] == "Disarmed"
    wait_for(maintenance, lambda r: "press Arm / Reset to arm" in r[1], 14)
    assert maintenance.arm()[2] == "Armed"
    assert maintenance.scan(pumpdown)[2].startswith("Armed / ")

    maintenance.mode = 0
    maintenance.state = saved_maintenance
    for _ in range(25):
        row = maintenance.scan(16, fault=11)
        assert row[12] == all_off
    assert int(row[9]) & (1 << 25)

    maintenance.mode=1
    maintenance.state=all_open_state
    row = maintenance.scan(vent_close)
    assert "Let-up OPEN" not in row[12] and "Cryo OPEN" in row[12]
    row = maintenance.scan(fault=20)
    assert row[12] == all_off and row[2] == "Disarmed" and row[33] == "Mode unavailable"
    for _ in range(12):
        row = maintenance.scan(16)
    assert row[2] == "Disarmed" and int(row[15]) == 85
    assert maintenance.arm()[2] == "Armed"

    # A manual tap at low pressure drops IG enable and waits for OFF, even in Maintenance.
    maintenance.state=at_dual
    assert maintenance.arm()[2] == "Armed"
    maintenance.scan(pumpdown)
    row = wait_for(maintenance, lambda r: r[18:20]==["1","ON"], 65)
    assert row[2] == "Armed / High-vacuum hold"
    assert maintenance.scan(contact=1)[18] == "1"
    row = maintenance.scan(contact=2,elapsed=100)
    assert lamp_state(row,1)==1 and "Waiting for filament OFF" in row[1]
    assert row[2]=="Armed" and "Cryo OPEN command" in row[12]
    row = wait_for(maintenance, lambda r: lamp_state(r,1)==2, 8)
    assert row[18]=="0" and row[9]=="0" and lamp_state(row,2)==lamp_state(row,3)==2

    # Automatic IG start is available at low pressure during manual valve operation.
    ig = Session()
    assert ig.arm()[2] == "Armed"
    ig.state = manual_roughing
    ig.scan(rough_close)
    wait_for(ig, lambda r: int(r[7]) & 4, 12)
    assert "Turbo OPEN command" in ig.scan(turbo_open)[12]
    manual_vacuum = wait_for(ig, lambda r: r[18:20]==["1","ON"], 180)
    assert manual_vacuum[2] == "Armed"
    ig_at_low = ig.state
    assert ig.scan(ig_toggle)[19] == "Turning OFF"
    for _ in range(12):
        row = ig.scan()
    assert row[18:20] == ["0", "OFF - operator selected"]
    ig.scan(stop)
    assert ig.arm()[2] == "Armed"
    assert ig.scan()[19] == "OFF - operator selected"
    assert ig.scan(ig_toggle)[19] == "Starting filament"
    wait_for(ig, lambda r: r[18]=="1", 45)
    for fault, meaning in ((21,"Overpressure"), (22,"Broken filament"), (23,"Safety feedback lost")):
        ig.state = ig_at_low
        row = ig.scan(fault=fault)
        assert meaning in row[21] and meaning in row[34] and row[9] == "0"
        for _ in range(12):
            row = ig.scan()
        assert row[18] == "0" and meaning in row[21]
        assert ig.scan(ig_toggle)[19] == "Starting filament"
    auto.state = at_dual
    row = auto.scan(fault=24)
    assert row[12] == all_off and row[18] == "0"
    for _ in range(12):
        row = auto.scan(16)
    assert row[2] == "Disarmed" and int(row[9]) and int(row[15]) == 85 and row[12] == all_off
    assert auto.arm()[2] == "Armed"
    print("Offline v2 verified: unrestricted Maintenance, five-second vent hold, one-press recovery, Hornet, IG and EST cutoff.")


if v2:
    verify_v2()
    sys.exit()


manual = Session()
first = manual.scan()
assert first[2:4] == ["MANUAL / Disarmed", "760 simulated Torr"] and int(first[5]) == 85
assert int(first[15]) == 85
assert first[16:20] == ["CG1   760 Torr", "OFF", "0", "OFF"]
assert int(first[7]) & 6 == 0 and manual.scan(16)[2].endswith("Disarmed")
absent_cg = Session()
absent_cg.scan()
for _ in range(7):
    absent = absent_cg.scan(fault=17)
assert absent[16] == "NO CG2"
for _ in range(7):
    absent = absent_cg.scan(fault=16)
assert absent[16] == "NO CG1"
assert manual.arm()[2].endswith("Armed")
assert manual.scan(256)[17:20] == ["OFF", "0", "OFF - pressure interlock"]
vent_request = manual.scan(2)
assert vent_request[12] == "Let-up OPEN command" and lamp_state(vent_request, 1) == 2
conflict = manual.scan(3)
assert int(conflict[10]) & 8192 and int(conflict[9]) & 8192
assert conflict[12] == "Roughing request inhibited, Let-up request inhibited"
assert int(conflict[13]) == 3 and int(conflict[15]) == 85
for _ in range(12):
    manual.scan()
assert manual.arm()[2].endswith("Disarmed")
assert manual.arm()[2].endswith("Armed")
turbo_at_atmosphere = manual.scan(4)
assert int(turbo_at_atmosphere[9]) & (1 << 23)
assert lamp_state(turbo_at_atmosphere, 2) == 1 and turbo_at_atmosphere[12] == "Turbo request inhibited"

# Each gate lamp follows its own simulated reeds through opening and closing.
gates = Session()
assert gates.arm()[2].endswith("Armed")
for scan_index in range(150):
    roughing = gates.scan(1)
    assert lamp_state(roughing, 0) == 2
    if scan_index == 5:
        assert float(roughing[3].split()[0]) > 400
    if float(roughing[3].split()[0]) < 0.025:
        break
assert float(roughing[3].split()[0]) < 0.025
for _ in range(10):
    idle = gates.scan()
assert int(idle[15]) == 85
for selector, lamp, name in ((4, 2, "Turbo"), (8, 3, "Cryo")):
    requested = gates.scan(selector)
    assert requested[12] == name + " OPEN command" and lamp_state(requested, lamp) == 1
    assert lamp_state(gates.scan(selector), lamp) == 0
    for _ in range(3):
        opened = gates.scan(selector)
    assert lamp_state(opened, lamp) == 2 and not int(opened[9])
    if selector == 4:
        for _ in range(95):
            low = gates.scan(selector)
            if float(low[3].split()[0]) <= 1e-3:
                break
        assert gates.scan(selector | 256)[17:20] == ["Starting", "0", "Starting filament"]
        for _ in range(95):
            low = gates.scan(selector)
            if low[18] == "1" and float(low[17].split()[0]) < 9e-5:
                break
        assert low[18] == "1" and float(low[17].split()[0]) < 9e-5
    gates.scan()
    assert lamp_state(gates.scan(), lamp) == 0
    for _ in range(3):
        closed = gates.scan()
    assert int(closed[15]) == 85 and not int(closed[9])

# A manual vent can hand off to automatic pumpdown with a fresh start once settled.
direct = Session()
assert direct.arm()[2].endswith("Armed")
assert direct.scan(2)[12] == "Let-up OPEN command"
direct.scan()
early = direct.scan(32)
assert early[2] == "MANUAL / Armed" and "wait for closure" in early[1] and int(early[9]) == 0
for _ in range(10):
    held_start = direct.scan(32)
    assert held_start[12] == "All opening outputs off"
direct.scan()
accepted = direct.scan(32)
assert accepted[2] == "MANUAL / AUTO - Roughing" and lamp_state(accepted, 0) == 2
manual_in_auto = direct.scan(4)
assert int(manual_in_auto[9]) & 1024 and "OPEN command" not in manual_in_auto[12]
assert lamp_state(manual_in_auto, 0) == 1 and lamp_state(manual_in_auto, 2) == 1
held_selector = direct.scan(4)
assert int(held_selector[4]) == 0 and int(held_selector[9]) == int(manual_in_auto[9])

def reach_turbo(model, injected=0):
    assert model.arm(mode=2)[2].endswith("Armed")
    start = model.scan(32, mode=2)
    assert start[12] == "Roughing OPEN command" and lamp_state(start, 0) == 2 and int(start[13]) == 0
    roughing_isolated = False
    for _ in range(175):
        row = model.scan(mode=2, fault=injected)
        assert "Cryo OPEN command" not in row[12] and lamp_state(row, 3) == 1
        if row[2].endswith("Isolating roughing path"):
            assert lamp_state(row, 0) == 1 and lamp_state(row, 2) == 1
            roughing_isolated = True
        if "Turbo OPEN command" in row[12]:
            assert roughing_isolated and lamp_state(row, 0) == 1
        if lamp_state(row, 2) == 2 or int(row[9]):
            return row
    raise AssertionError("Pumpdown did not reach Turbo")


auto = Session()
vacuum = reach_turbo(auto)
assert vacuum[2] == "AUTO / Turbo high vacuum" and vacuum[12] == "Turbo OPEN command"
assert float(vacuum[3].split()[0]) <= 0.02 and vacuum[18] == "0"
at_turbo = auto.state
saw_start = False
saw_turbo_closed = False
for _ in range(175):
    vacuum = auto.scan(mode=2)
    assert not int(vacuum[9])
    if vacuum[17] == "Starting":
        assert lamp_state(vacuum, 2) == 2 and vacuum[18] == "0" and lamp_state(vacuum, 3) == 1
        saw_start = True
    if vacuum[2].endswith("Isolating Turbo for Cryo"):
        assert vacuum[12] == "All opening outputs off"
        saw_turbo_closed = True
    if "Cryo OPEN command" in vacuum[12]:
        assert saw_turbo_closed and lamp_state(vacuum, 2) == 1
        assert vacuum[18] == "1" and float(vacuum[17].split()[0]) < 1e-4
    if lamp_state(vacuum, 3) == 2:
        break
assert saw_start and vacuum[2] == "AUTO / Cryo high vacuum" and lamp_state(vacuum, 3) == 2
at_cryo = auto.state
assert auto.scan(mode=2)[17] != vacuum[17]
assert auto.scan(64, mode=2)[2].endswith("Preparing to vent")
vented = False
for _ in range(65):
    row = auto.scan(mode=2)
    if row[12] == "Let-up OPEN command":
        assert lamp_state(row, 1) == 2 and int(row[13]) == 0
        assert row[18] == "0" and lamp_state(row, 3) == 1 and lamp_state(row, 2) == 1
        vented = True
    if row[2] == "AUTO / Armed":
        break
assert vented and row[2] == "AUTO / Armed" and float(row[3].split()[0]) >= 700
assert int(row[15]) == 85

jammed = reach_turbo(Session(), injected=11)
assert int(jammed[9]) & (1 << 25)
assert int(reach_turbo(Session(), injected=6)[9]) & (1 << 20)

warm_cryo = Session()
warm_cryo.state = at_turbo
for _ in range(250):
    warm = warm_cryo.scan(mode=2, fault=4)
    assert "Cryo OPEN command" not in warm[12] and lamp_state(warm, 3) == 1
    if int(warm[9]):
        break
assert int(warm[9]) & (1 << 26)

bad_ig = Session()
bad_ig.state = at_turbo
for _ in range(150):
    failed_ig = bad_ig.scan(mode=2, fault=18)
    assert failed_ig[18] == "0" and "Cryo OPEN command" not in failed_ig[12]
    if failed_ig[19].endswith("start unconfirmed"):
        break
assert failed_ig[19] == "OFF - start unconfirmed"

ig_override = Session()
ig_override.state = at_cryo
assert ig_override.scan(256, mode=2)[19] == "Turning OFF"
for _ in range(12):
    disabled = ig_override.scan(mode=2)
    assert disabled[19] != "Starting filament" and disabled[12] == "Cryo OPEN command"
assert disabled[17:20] == ["OFF", "0", "OFF - operator selected"]

signal_loss = Session()
signal_loss.state = at_turbo
disconnected = signal_loss.scan(mode=2, fault=1)
assert int(disconnected[9]) & (1 << 21) and "command" not in disconnected[12]

panel_loss = Session()
assert panel_loss.arm()[2].endswith("Armed")
assert panel_loss.scan(1)[12] == "Roughing OPEN command"
unavailable = panel_loss.scan(1 | 16, fault=15)
assert unavailable[2] == "MODE UNAVAILABLE / Fault latched" and unavailable[13:15] == ["0", "0"]
assert int(unavailable[5]) == 80 and "command" not in unavailable[12]
for _ in range(12):
    held = panel_loss.scan(16)
    assert held[2].endswith("Fault latched")
assert panel_loss.arm()[2].endswith("Disarmed")
assert panel_loss.arm()[2].endswith("Armed")

stop = Session()
assert stop.arm()[2].endswith("Armed")
assert stop.scan(1)[12] == "Roughing OPEN command"
stopped = stop.scan(1 | 128)
assert stopped[2] == "MANUAL / Stopped by operator" and int(stopped[9]) == 0
assert stopped[12] == "Roughing request inhibited" and lamp_state(stopped, 0) == 1
assert "OPEN command" not in stop.scan(1)[12]

stop_auto = Session()
stop_auto.state = at_turbo
stopped = stop_auto.scan(128, mode=2)
assert stopped[2] == "AUTO / Stopped by operator" and int(stopped[9]) == 0
assert stopped[12] == "All opening outputs off" and lamp_state(stopped, 2) == 2
assert lamp_state(stop_auto.scan(mode=2), 2) == 0
for _ in range(9):
    closed = stop_auto.scan(mode=2)
assert int(closed[15]) == 85 and int(closed[9]) == 0
assert closed[3] == stopped[3]
assert stop_auto.arm(mode=2)[2] == "AUTO / Armed"

stuck_after_stop = Session()
stuck_after_stop.state = at_turbo
assert int(stuck_after_stop.scan(128, mode=2, fault=11)[9]) == 0
for _ in range(10):
    failed_to_close = stuck_after_stop.scan(mode=2, fault=11)
assert int(failed_to_close[9]) & (1 << 25)

print("Offline model verified: valve lamps, Turbo-to-Cryo handoff, independent gauge readings, IG control/proof, vent, stop, and input loss.")
