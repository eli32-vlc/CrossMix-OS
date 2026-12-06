#!/usr/bin/env python3
"""VM test for hapticd: fake gamepad (uinput), fake GPIO (FIFO), fake TrimUI
settings shm and a fake MainUI process. Run as root:
    sudo python3 test_hapticd.py [qemu-aarch64-static] ../../../System/bin/hapticd
"""
import ctypes, os, select, statistics, subprocess, sys, tempfile, threading, time
import evdev
from evdev import ecodes as e

CMD = sys.argv[1:] or ["qemu-aarch64-static", os.path.join(os.path.dirname(__file__), "../../../System/bin/hapticd")]
KEY = 0x48415054
QEMU = "qemu" in os.path.basename(CMD[0])
libc = ctypes.CDLL(None, use_errno=True)
libc.shmat.restype = ctypes.c_void_p
shmid = libc.shmget(KEY, 80, 0o1000 | 0o666)
assert shmid >= 0, os.strerror(ctypes.get_errno())
shm = (ctypes.c_int32 * 20).from_address(libc.shmat(shmid, None, 0))
shm[12], shm[17] = 4, 1

tmp = tempfile.mkdtemp()
gpio = os.path.join(tmp, "gpio227_value")
os.mkfifo(gpio)
rfd = os.open(gpio, os.O_RDONLY | os.O_NONBLOCK)
keep_w = os.open(gpio, os.O_WRONLY)  # keeps the FIFO from reporting HUP between daemon sessions
edges = []  # (t, '1'|'0')
lock = threading.Lock()

def reader():
    while True:
        select.select([rfd], [], [])
        t = time.monotonic()
        for c in os.read(rfd, 64).decode():
            with lock:
                edges.append((t, c))
threading.Thread(target=reader, daemon=True).start()

CAPS = {e.EV_KEY: [e.BTN_SOUTH, e.BTN_EAST, e.BTN_NORTH, e.BTN_WEST, e.BTN_TL, e.BTN_TR, e.BTN_SELECT, e.BTN_START,
                   e.BTN_MODE, e.BTN_DPAD_UP, e.BTN_DPAD_DOWN, e.BTN_DPAD_LEFT, e.BTN_DPAD_RIGHT],
        e.EV_ABS: [(e.ABS_X, evdev.AbsInfo(0, -32768, 32767, 16, 128, 0)), (e.ABS_Y, evdev.AbsInfo(0, -32768, 32767, 16, 128, 0)),
                   (e.ABS_HAT0X, evdev.AbsInfo(0, -1, 1, 0, 0, 0)), (e.ABS_HAT0Y, evdev.AbsInfo(0, -1, 1, 0, 0, 0))]}
decoy1 = evdev.UInput(CAPS, name="Some Keyboard")  # right caps, wrong name
decoy2 = evdev.UInput({e.EV_KEY: [e.BTN_SOUTH, e.BTN_EAST]}, name="TRIMUI Player1")  # right name, no hat
pad = evdev.UInput(CAPS, name="TRIMUI Player1")
time.sleep(0.5)  # let udev settle the new nodes before the daemon starts

log = open(os.path.join(tmp, "hapticd.log"), "w+")
daemon = subprocess.Popen(CMD + ["-v", "-g", gpio, "-k", hex(KEY)], stderr=log)

def logtext():
    log.flush(); log.seek(0); return log.read()

def wait_log(s, n=1, timeout=5):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if logtext().count(s) >= n:
            return
        time.sleep(0.02)
    raise AssertionError(f"timeout waiting for {s!r}\n{logtext()}")

def pulses_since(t0):
    with lock:
        ev = [x for x in edges if x[0] >= t0]
    out, on = [], None
    for t, c in ev:
        if c == "1": on = t
        elif c == "0" and on is not None: out.append((on, (t - on) * 1000)); on = None
    return out

def emit(dev, *evs):
    for ty, code, val in evs:
        dev.write(ty, code, val)
    dev.syn()

def settle(): time.sleep(0.3)

class FakeUI:
    def __init__(self, node):
        self.p = subprocess.Popen([sys.executable, "-c",
            "import sys;open('/proc/self/comm','w').write('MainUI');f=open(sys.argv[1],'rb');print('ok',flush=True);sys.stdin.read()",
            node], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        assert self.p.stdout.readline().strip() == b"ok"
    def stop(self):
        self.p.stdin.close(); self.p.wait()

results = []
def check(name, cond, detail=""):
    results.append((name, bool(cond), detail))
    print(("PASS " if cond else "FAIL ") + name + (f"  [{detail}]" if detail else ""), flush=True)

def daemon_fds():
    return {os.readlink(f"/proc/{daemon.pid}/fd/{f}") for f in os.listdir(f"/proc/{daemon.pid}/fd")}

try:
    time.sleep(1.0)
    t0 = time.monotonic(); emit(pad, (e.EV_KEY, e.BTN_EAST, 1)); emit(pad, (e.EV_KEY, e.BTN_EAST, 0)); settle()
    check("no pulses while MainUI is not running", not pulses_since(t0))
    check("gamepad not held open while MainUI is not running", pad.device.path not in daemon_fds())

    ui = FakeUI(pad.device.path)
    wait_log("hapticd: gamepad ")
    picked = [l for l in logtext().splitlines() if "hapticd: gamepad " in l][-1]
    check("picks the real pad by name + caps (not decoys)", pad.device.path in picked, picked)

    t0 = time.monotonic(); emit(pad, (e.EV_ABS, e.ABS_HAT0X, 1)); settle(); emit(pad, (e.EV_ABS, e.ABS_HAT0X, 0)); settle()
    p = pulses_since(t0)
    check("D-pad press -> one selection tick (~12 ms)", len(p) == 1 and 8 <= p[0][1] <= 25, p and f"{p[0][1]:.1f} ms")

    t0 = time.monotonic(); emit(pad, (e.EV_KEY, e.BTN_EAST, 1)); emit(pad, (e.EV_KEY, e.BTN_EAST, 0)); settle()
    emit(pad, (e.EV_KEY, e.BTN_SOUTH, 1)); emit(pad, (e.EV_KEY, e.BTN_SOUTH, 0)); settle()
    p = pulses_since(t0)
    check("A and B -> impact pulses (~22 ms)", len(p) == 2 and all(18 <= d <= 35 for _, d in p), [f"{d:.1f}" for _, d in p])

    lat = []
    for i in range(10):
        n = len(edges); t = time.monotonic(); emit(pad, (e.EV_ABS, e.ABS_HAT0Y, 1 if i % 2 else -1))
        while len(edges) == n: time.sleep(0.0005)
        lat.append((edges[n][0] - t) * 1000); emit(pad, (e.EV_ABS, e.ABS_HAT0Y, 0)); time.sleep(0.15)
    check("input -> motor latency (median)", statistics.median(lat) < 10, f"median {statistics.median(lat):.2f} ms, max {max(lat):.2f} ms")

    t0 = time.monotonic()
    for _ in range(5):
        emit(pad, (e.EV_ABS, e.ABS_HAT0X, 1)); time.sleep(0.06); emit(pad, (e.EV_ABS, e.ABS_HAT0X, 0)); time.sleep(0.06)
    settle()
    check("fast taps (120 ms apart) each get a tick", len(pulses_since(t0)) == 5, len(pulses_since(t0)))

    t0 = time.monotonic(); emit(pad, (e.EV_KEY, e.BTN_DPAD_DOWN, 1))
    for _ in range(100):
        time.sleep(0.01); emit(pad, (e.EV_KEY, e.BTN_DPAD_DOWN, 2))
    emit(pad, (e.EV_KEY, e.BTN_DPAD_DOWN, 0)); settle()
    p = pulses_since(t0); gaps = [(b[0] - a[0]) * 1000 for a, b in zip(p, p[1:])]
    check("100 key repeats in ~1.1 s -> regular light ticks, no buzz",
          7 <= len(p) <= 12 and min(gaps) >= 100 and all(d < 15 for _, d in p[1:]),
          f"{len(p)} pulses, min gap {min(gaps):.0f} ms, repeat len {max(d for _, d in p[1:]):.1f} ms")

    t0 = time.monotonic()
    for v in range(0, 32768, 2048): emit(pad, (e.EV_ABS, e.ABS_X, v)); time.sleep(0.005)
    for i in range(20): emit(pad, (e.EV_ABS, e.ABS_X, 14000 if i % 2 else 18500)); time.sleep(0.01)
    emit(pad, (e.EV_ABS, e.ABS_X, 0)); time.sleep(0.05); emit(pad, (e.EV_ABS, e.ABS_X, -32768)); time.sleep(0.05)
    emit(pad, (e.EV_ABS, e.ABS_X, 0)); settle()
    if QEMU:  # qemu-user has no evdev ioctls, so EVIOCGABS fails and stick ticks are (loudly) off
        check("stick under qemu: EVIOCGABS unsupported is logged, no stray ticks",
              len(pulses_since(t0)) == 0 and "EVIOCGABS stick 0" in logtext())
    else:
        check("stick: one tick per push, hysteresis ignores edge jitter", len(pulses_since(t0)) == 2, len(pulses_since(t0)))

    t0 = time.monotonic(); emit(pad, (e.EV_ABS, e.ABS_HAT0X, 1)); time.sleep(0.004); emit(pad, (e.EV_KEY, e.BTN_EAST, 1)); settle()
    emit(pad, (e.EV_ABS, e.ABS_HAT0X, 0), (e.EV_KEY, e.BTN_EAST, 0)); settle()
    p = pulses_since(t0)
    check("tick then A within 4 ms -> single pulse upgraded to impact", len(p) == 1 and p[0][1] >= 18, p and f"{p[0][1]:.1f} ms")

    for idx, val, name in ((17, 0, "rumbleswitch off"), (12, 0, "rumblelevel 0")):
        old = shm[idx]; shm[idx] = val
        t0 = time.monotonic(); emit(pad, (e.EV_KEY, e.BTN_EAST, 1)); emit(pad, (e.EV_KEY, e.BTN_EAST, 0)); settle()
        check(f"{name} -> no pulse", not pulses_since(t0))
        shm[idx] = old
    t0 = time.monotonic(); emit(pad, (e.EV_KEY, e.BTN_EAST, 1)); emit(pad, (e.EV_KEY, e.BTN_EAST, 0)); settle()
    check("rumble back on -> pulse", len(pulses_since(t0)) == 1)

    lens = {}
    for lvl in (1, 5):
        shm[12] = lvl; time.sleep(0.15)
        t0 = time.monotonic(); emit(pad, (e.EV_KEY, e.BTN_EAST, 1)); emit(pad, (e.EV_KEY, e.BTN_EAST, 0)); settle()
        p = pulses_since(t0); lens[lvl] = p[0][1] if len(p) == 1 else None
    shm[12] = 4
    check("rumblelevel scales pulse length (1 shorter than 5, both felt)",
          lens[1] and lens[5] and 12 <= lens[1] < lens[5], f"level1 {lens[1]} ms, level5 {lens[5]} ms")

    st0 = open(f"/proc/{daemon.pid}/stat").read().split(); time.sleep(3)
    st1 = open(f"/proc/{daemon.pid}/stat").read().split()
    ticks = sum(int(st1[i]) - int(st0[i]) for i in (13, 14))
    check("idle CPU over 3 s (no busy loop)", ticks <= 1, f"{ticks} clock ticks")

    ui.stop()  # closes the pad explicitly before exiting, like SDL_Quit() would
    t0 = time.monotonic(); emit(pad, (e.EV_KEY, e.BTN_EAST, 1)); emit(pad, (e.EV_KEY, e.BTN_EAST, 0)); wait_log("MainUI gone"); settle()
    check("MainUI exit -> haptics off, pad and GPIO closed",
          not pulses_since(t0) and pad.device.path not in daemon_fds() and gpio not in daemon_fds())

    game = subprocess.Popen([sys.executable, "-c", "import sys;f=open(sys.argv[1],'rb');sys.stdin.read()", pad.device.path], stdin=subprocess.PIPE)
    time.sleep(0.5); emit(pad, (e.EV_KEY, e.BTN_EAST, 1)); emit(pad, (e.EV_KEY, e.BTN_EAST, 0)); settle()
    check("game opening the pad -> still no haptics", not pulses_since(t0) and "MainUI running" not in logtext().split("MainUI gone")[-1])
    game.stdin.close(); game.wait()

    ui = FakeUI(pad.device.path); wait_log("MainUI running", 2); wait_log("hapticd: gamepad ", 2)
    old_path = pad.device.path; pad.close()
    pad = evdev.UInput(CAPS, name="TRIMUI Player1"); time.sleep(0.5)
    wait_log("hapticd: gamepad ", 3)
    t0 = time.monotonic(); emit(pad, (e.EV_KEY, e.BTN_EAST, 1)); emit(pad, (e.EV_KEY, e.BTN_EAST, 0)); settle()
    check("gamepad recreated by inputd -> reattached", len(pulses_since(t0)) == 1, f"{old_path} -> {pad.device.path}")

    emit(pad, (e.EV_KEY, e.BTN_EAST, 1)); time.sleep(0.005); daemon.terminate(); rc = daemon.wait(5); time.sleep(0.1)
    check("SIGTERM mid-pulse -> clean exit, motor left off", rc == 0 and edges[-1][1] == "0", f"rc={rc} last={edges[-1][1]}")
    ui.stop()
finally:
    if daemon.poll() is None: daemon.kill()
    libc.shmctl(shmid, 0, None)
    print("---- daemon log ----"); print(logtext())
failed = [r for r in results if not r[1]]
print(f"{len(results) - len(failed)}/{len(results)} passed")
sys.exit(1 if failed else 0)
