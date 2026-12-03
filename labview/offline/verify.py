"""Exercise the shipped model through the same pipe protocol used by the VI."""
from pathlib import Path
import subprocess
import sys

EXE = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).with_name("MAIZE.Offline.exe")


class Session:
    def __init__(self):
        self.state = ""

    def scan(self, requests=0, mode=1, fault=0):
        result = subprocess.run([str(EXE)], input=f"{requests} {mode} {fault} {self.state}",
                                text=True, capture_output=True, check=True, timeout=5)
        row = result.stdout.strip().split("|")
        assert len(row) == 20 and row[11] == "1", row
        self.state = row[0]
        return row

    def arm(self, mode=1):
        for _ in range(9):
            self.scan(mode=mode)
        row = self.scan(16, mode)
        self.scan(mode=mode)
        return row


def lamp_state(row, valve):
    return (int(row[15]) >> (2 * valve)) & 3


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
