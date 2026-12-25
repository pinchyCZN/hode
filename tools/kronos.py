#!/usr/bin/env python3
"""
kronos.py -- talk to Kronos's GDB stub, to test and debug hode_sat.

Kronos started with --gdb=PORT (tools/sat_build.py --gdb PORT) halts
when this connects; the commands run in order, then the emulation runs
on unless --halt is given. One command is given as words; several,
each quoted as one argument, run on one connection:

    py -3.10 tools/kronos.py status
    py -3.10 tools/kronos.py "input right" "frames 30" "shot a.png"

Commands (docs/saturn_boot.txt 6):

    status            g_satStatus, the skeleton's or the game's
                      counters, 60 frames apart
    log               g_satLog, what the program wrote
    wav start F       record the SCSP's output to F, 44.1 kHz stereo,
    wav stop          until stop
    framelog [FROM]   each game frame's work, from video RAM: spread,
                      slowest, runs over 80 ms
    profile start     Kronos's SH-2 cycle profiler: start (clears it),
    profile stop      stop,
    profile dump F    write it to F,
    profile report F [N]  and the top N functions of F, named
    frames N          run N frames, stop at the end of the last
    frame             frames ended so far
    until N           run until the game's own frame counter reaches N
    input B+B...      hold pad 1 buttons until the next input: up down
                      left right start a b c x y z l r, or none
    reset             reset, and the --binary program again
    save FILE         save state
    load FILE         load state
    shot FILE         the picture on Kronos's screen, as an image
    vshot FILE.png    NBG0's bitmap decoded from VRAM through the
                      palette, without Kronos's renderer
    regs              the master SH-2's registers
    read ADDR LEN     memory as hex, ADDR hex or a symbol of
                      build/sat/hode_sat.elf (through sh2eb-elf-nm)
    cpus              both SH-2s' PC, PR, SR and cycles
    monitor TEXT      any stub monitor command
    quit              close Kronos
"""

import argparse
import os
import socket
import struct
import subprocess
import sys
import time
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# HODE_SH2_TOOLCHAIN when set, as tools/sat_build.py
TOOLCHAIN = os.environ.get("HODE_SH2_TOOLCHAIN") or \
    r"n:\DEV\GAMES\SATURN\sh2-gcc_16.2.0-win\toolchain"
# the ELF tools/sat_build.py last ran, else the game's
RUN_TXT = os.path.join(ROOT, "build", "sat", "run.txt")
GAME_ELF = os.path.join(ROOT, "build", "sat", "game", "hode_sat.elf")


def default_elf():
    if os.path.exists(RUN_TXT):
        with open(RUN_TXT) as f:
            path = f.read().strip()
        if os.path.exists(path):
            return path
    return GAME_ELF


ELF = default_elf()
CHUNK = 0x1000   # bytes per 'm' request; the stub answers up to 0x1800

REG_NAMES = ["r%d" % i for i in range(16)] + ["pc", "pr", "gbr", "vbr",
                                               "mach", "macl", "sr"]


class Stub:
    """The GDB remote serial protocol, all-stop, with acknowledgements."""

    def __init__(self, port, timeout=10.0):
        deadline = time.time() + timeout
        while True:
            try:
                self.sock = socket.create_connection(("127.0.0.1", port), 2)
                break
            except OSError:
                if time.time() > deadline:
                    raise
                time.sleep(0.25)
        self.sock.settimeout(timeout)
        self.buf = b""
        # The stub halts when we connect and sends its stop reply unasked,
        # then waits for an acknowledgement: GDB opens with '+'.
        self.sock.sendall(b"+")
        self.stop = self.recv()

    def _byte(self):
        while not self.buf:
            data = self.sock.recv(65536)
            if not data:
                raise ConnectionError("the stub closed the connection")
            self.buf += data
        b, self.buf = self.buf[:1], self.buf[1:]
        return b

    def send(self, data):
        pkt = data.encode("latin-1")
        frame = b"$" + pkt + b"#%02x" % (sum(pkt) & 0xFF)
        while True:
            self.sock.sendall(frame)
            b = self._byte()
            while b not in (b"+", b"-"):
                b = self._byte()
            if b == b"+":
                return

    def recv(self):
        while self._byte() != b"$":
            pass
        data = b""
        while True:
            b = self._byte()
            if b == b"#":
                break
            data += b
        self._byte()
        self._byte()
        self.sock.sendall(b"+")
        # run-length encoding: X*N repeats X N-29 more times
        out = bytearray()
        i = 0
        while i < len(data):
            if data[i:i + 1] == b"*" and out:
                out += out[-1:] * (data[i + 1] - 29)
                i += 2
            else:
                out += data[i:i + 1]
                i += 1
        return out.decode("latin-1")

    def cmd(self, data):
        self.send(data)
        return self.recv()

    def read(self, addr, length):
        out = b""
        while length > 0:
            n = min(length, CHUNK)
            r = self.cmd("m%x,%x" % (addr, n))
            if r.startswith("E"):
                raise IOError("read %08X: %s" % (addr, r))
            out += bytes.fromhex(r)
            addr += n
            length -= n
        return out

    def regs(self):
        r = bytes.fromhex(self.cmd("g"))
        return dict(zip(REG_NAMES, struct.unpack(">%dI" % (len(r) // 4), r)))

    def monitor(self, text):
        r = self.cmd("qRcmd," + text.encode("ascii").hex())
        out = ""
        while r.startswith("O"):          # console output, then OK
            out += bytes.fromhex(r[1:]).decode("latin-1")
            r = self.recv()
        if r not in ("OK", ""):
            out += bytes.fromhex(r).decode("latin-1")
        return out

    def cont(self):
        self.send("c")                    # the reply comes when it stops

    def halt(self):
        self.sock.sendall(b"\x03")
        return self.recv()


def symbols(elf):
    nm = os.path.join(TOOLCHAIN, "bin", "sh2eb-elf-nm.exe")
    out = subprocess.run([nm, elf], capture_output=True, text=True).stdout
    syms = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3:
            name = parts[2]
            syms[name] = int(parts[0], 16)
            if name.startswith("_"):
                syms.setdefault(name[1:], int(parts[0], 16))
    return syms


def address(text, syms):
    """A hex address, a symbol, or a symbol+hex offset."""
    base, plus, off = text.partition("+")
    try:
        addr = int(base, 16)
    except ValueError:
        if base not in syms:
            sys.exit("no symbol %s in %s" % (base, ELF))
        addr = syms[base]
    return addr + (int(off, 16) if plus else 0)


# g_satStatus: the skeleton's (sat_skeleton.cpp) and the game's
# (sat_status.h), told apart by their first word
STATUS_SKELETON = ["magic", "frames", "fps100", "drawUs", "copyUs",
                   "textUs", "busyUs", "pad", "fill32Us"]
STATUS_GAME = ["magic", "phase", "level", "frames", "workUs", "maxWorkUs",
               "sumWorkMs", "levelFrames", "cdSectors", "cdMs",
               "boxUsedKb", "boxPeakKb", "pad", "replay", "replayFrames",
               "replayChecked", "replayMismatches", "replayFirstMismatch",
               "voices", "voicesMax", "scspMisses", "scspResidentKb",
               "scspUploadKb", "scspUploadUsMax", "vsyncWaitUs",
               "cdPrefetched", "cdCacheHits"]
MAGIC_GAME = 0x4847414D


def read_status(stub, syms):
    addr = address("g_satStatus", syms)
    magic, = struct.unpack(">I", stub.read(addr, 4))
    names = STATUS_GAME if magic == MAGIC_GAME else STATUS_SKELETON
    raw = stub.read(addr, 4 * len(names))
    return names, dict(zip(names, struct.unpack(">%dI" % len(names), raw)))


def read_log(stub, syms):
    """g_satLog, a ring (sat_log.h): its text in the order written."""
    size = 4096   # sat_log.h kSatLogSize
    pos, = struct.unpack(">I", stub.read(address("g_satLogPos", syms), 4))
    ring = stub.read(address("g_satLog", syms), size)
    if pos <= size:
        text = ring[:pos]
    else:
        text = ring[pos % size:] + ring[:pos % size]
    return text.decode("latin-1")


def vram_shot(stub, syms, path):
    """The VDP2's NBG0 bitmap, 8 bits a pixel in palette 0 of color RAM
    mode 0 (RGB555), cut to the 320x224 screen: what sat_hw.cpp sets
    up, not a general VDP2 renderer."""
    w, h, pitch = 320, 224, 512
    cram = struct.unpack(">256H", stub.read(0x25F00000, 512))
    pal = []
    for c in cram:
        r, g, b = (c & 31) << 3, ((c >> 5) & 31) << 3, ((c >> 10) & 31) << 3
        pal.append(bytes((r, g, b)))
    # the page NBG0 shows: VDP2's MPOFN reads back 0, so the program's
    # own note of it, g_satShownPage (sat_hw.cpp)
    page = 0
    if "g_satShownPage" in syms:
        page = struct.unpack(">I", stub.read(syms["g_satShownPage"], 4))[0] & 7
    vram = stub.read(0x25E00000 + page * 0x20000, pitch * h)
    raw = b"".join(b"\0" + b"".join(pal[p] for p in
                                    vram[y * pitch:y * pitch + w])
                   for y in range(h))

    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + \
            struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n" + \
        chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + \
        chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


FRAMELOG = 0x25E70000   # sat_status.h SAT_VRAM_FRAMELOG
FRAMELOG_SIZE = 0xF000


def frame_log(stub, syms, start):
    """Each game frame's work in ms from video RAM (sat_status.h): how
    they spread, the slowest, and the runs over the 80 ms budget."""
    names, st = read_status(stub, syms)
    count = min(st.get("frames", 0), FRAMELOG_SIZE)
    log = stub.read(FRAMELOG + start, max(0, count - start))
    if not log:
        print("no frames logged")
        return
    print("frames %d to %d" % (start, start + len(log) - 1))
    buckets = [(0, 40), (40, 60), (60, 80), (80, 100), (100, 160),
               (160, 255), (255, 256)]
    for lo, hi in buckets:
        n = sum(1 for v in log if lo <= v < hi)
        label = "%3d-%3d ms" % (lo, hi - 1) if hi < 256 else "255+ ms   "
        print("  %s %6d  %5.1f%%" % (label, n, 100.0 * n / len(log)))
    worst = sorted(range(len(log)), key=lambda i: -log[i])[:10]
    print("slowest: " + ", ".join("%d:%dms" % (start + i, log[i])
                                  for i in sorted(worst)))
    runs, i = [], 0
    while i < len(log):
        if log[i] > 80:
            j = i
            while j < len(log) and log[j] > 80:
                j += 1
            runs.append((start + i, j - i, max(log[i:j])))
            i = j
        else:
            i += 1
    runs.sort(key=lambda r: -r[1])
    print("longest runs over 80 ms (first frame, frames, worst ms): " +
          ", ".join("%d+%d:%d" % r for r in runs[:10]))


def profile_report(path, top):
    """A profile dump (monitor profile dump): functions by exclusive
    cycles, named from the ELF's symbols."""
    nm = os.path.join(TOOLCHAIN, "bin", "sh2eb-elf-nm.exe")
    out = subprocess.run([nm, "-C", "-n", ELF], capture_output=True,
                         text=True).stdout
    funcs = []
    for line in out.splitlines():
        parts = line.split(" ", 2)
        if len(parts) == 3 and parts[1] in "tTwW":
            funcs.append((int(parts[0], 16), parts[2]))
    addrs = [a for a, _ in funcs]

    def name(addr):
        import bisect
        i = bisect.bisect_right(addrs, addr) - 1
        if i < 0:
            return "%08x" % addr
        a, n = funcs[i]
        return n if a == addr else "%s+%x" % (n, addr - a)

    with open(path) as f:
        total = int(f.readline().split()[1])
        rows = [tuple(int(x, 16) if i == 0 else int(x)
                      for i, x in enumerate(line.split()))
                for line in f if line.strip()]
    print("total %.1f M cycles" % (total / 1e6))
    print("  excl%   incl%    calls  function")
    for addr, excl, incl, calls in rows[:top]:
        print("%6.1f  %6.1f %8d  %s" % (100.0 * excl / total,
                                        100.0 * incl / total, calls,
                                        name(addr)))


def run_frames(stub, n):
    """Run n frames and stop at the end of the last (monitor frames)."""
    stub.monitor("frames %d" % n)
    # well over n frames: the profiler can slow Kronos tenfold
    stub.sock.settimeout(60.0 + n)
    stub.cont()
    stop = stub.recv()
    stub.sock.settimeout(10.0)
    return stop


def frame_end(stub):
    """Commands that need a halt between two frames: get one if the
    target stopped inside a frame (a breakpoint or a step)."""
    if "halted inside" in stub.monitor("frame"):
        run_frames(stub, 1)


# Commands the stub or the Qt port answers as they are
PASS_THROUGH = {"input", "save", "load", "reset", "frame", "cpus", "quit"}


def do(stub, syms, words):
    cmd, rest = words[0], words[1:]
    if cmd == "status":
        names, a = read_status(stub, syms)
        run_frames(stub, 60)
        names, b = read_status(stub, syms)
        for k in names:
            print("%-11s %10d -> %10d" % (k, a[k], b[k])
                  if k not in ("magic", "phase") else
                  "%-11s %08X" % (k, b[k]))
    elif cmd == "until":
        # run until the game's frame counter (g_satStatus.frames) is N
        target = int(rest[0])
        while True:
            names, st = read_status(stub, syms)
            if st.get("frames", 0) >= target or st.get("phase") == 0xDEAD:
                print("game frame %d" % st.get("frames", 0))
                break
            # a game frame is 5 screen refreshes or more: close to the
            # target, step by one so as not to run past it
            left = target - st.get("frames", 0)
            run_frames(stub, 30 if left > 12 else 1)
    elif cmd == "wav":
        # the SCSP's output to a WAV (monitor wav); Kronos writes it
        if rest and rest[0] == "start":
            rest = ["start", os.path.abspath(" ".join(rest[1:]))]
        print(stub.monitor("wav " + " ".join(rest)), end="")
    elif cmd == "framelog":
        frame_log(stub, syms, int(rest[0]) if rest else 0)
    elif cmd == "profile":
        if rest and rest[0] == "dump":
            print(stub.monitor("profile dump " + os.path.abspath(rest[1])),
                  end="")
        elif rest and rest[0] == "report":
            profile_report(rest[1], int(rest[2]) if len(rest) > 2 else 30)
        else:
            print(stub.monitor("profile " + " ".join(rest)), end="")
    elif cmd == "log":
        print(read_log(stub, syms), end="")
    elif cmd == "frames":
        print(run_frames(stub, int(rest[0])))
    elif cmd == "regs":
        for k, v in stub.regs().items():
            print("%-5s %08X" % (k, v))
    elif cmd == "read":
        addr = address(rest[0], syms)
        data = stub.read(addr, int(rest[1], 0))
        for i in range(0, len(data), 16):
            print("%08X  %s" % (addr + i, data[i:i + 16].hex(" ")))
    elif cmd == "shot":
        # Kronos's own picture; it writes the file, so the path is absolute
        frame_end(stub)
        print(stub.monitor("shot " + os.path.abspath(rest[0])), end="")
    elif cmd == "vshot":
        vram_shot(stub, syms, rest[0])
        print("wrote %s" % rest[0])
    elif cmd in PASS_THROUGH:
        if cmd in ("save", "load"):
            rest = [os.path.abspath(" ".join(rest))]
        if cmd in ("save", "load", "reset"):
            frame_end(stub)
        print(stub.monitor(" ".join([cmd] + rest)), end="")
    elif cmd == "monitor":
        print(stub.monitor(" ".join(rest)), end="")
    else:
        sys.exit("unknown command %r (see --help)" % cmd)


def main():
    ap = argparse.ArgumentParser(
        description="Kronos GDB stub client.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=__doc__)
    ap.add_argument("--port", type=int, default=43434)
    ap.add_argument("--elf", default=ELF)
    ap.add_argument("--halt", action="store_true",
                    help="leave the emulation halted")
    ap.add_argument("command", nargs="+")
    args = ap.parse_args()
    # one command as words, or several each quoted as one argument
    if any(" " in c for c in args.command):
        commands = [c.split() for c in args.command]
    else:
        commands = [args.command]
    stub = Stub(args.port)
    syms = symbols(args.elf) if os.path.exists(args.elf) else {}
    quitting = False
    for words in commands:
        do(stub, syms, words)
        quitting = quitting or words[0] == "quit"
    if not args.halt and not quitting:
        stub.cont()
    stub.sock.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
