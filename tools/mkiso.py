#!/usr/bin/env python3
"""
mkiso.py -- a bootable Sega Saturn disc image: IP.BIN and ISO 9660.

Builds the boot block, IP.BIN, from a header written here, Sega's
security code and area codes read from the Saturn Orbit kit (never
stored in this repository), and a four-instruction initial program
that jumps to the first program. Then writes an ISO 9660 level 1 image
with IP.BIN in its system area, the first program as 0.BIN - the first
file of the root directory, which is the one the boot ROM loads - and
any other files flat in the root, plus a .cue for it.
docs/saturn_boot.txt describes the layout.

Usage:
    py -3.10 tools/mkiso.py --first build/sat/0.BIN --out build/sat/hode_sat.iso
        [--file NAME=PATH ...] [--dir DIR] [--title TEXT]
        [--areas JTUE] [--first-addr 06004000] [--sys-dir DIR]
        [--ip-out PATH]
"""

import argparse
import datetime
import os
import struct
import sys

SECTOR = 2048
SYSTEM_AREA = 16 * SECTOR          # sectors 0-15 hold IP.BIN
# Saturn Orbit's IP library: HODE_ORBIT_IP when set, else this path
SYS_DIR_ENV = "HODE_ORBIT_IP"
SYS_DIR = os.environ.get(SYS_DIR_ENV) or \
    r"E:\Saturn\SaturnOrbit\COMMON\IP_GASM\LIB"
AREAS = "JTUE"                     # the default area symbols
SEC_SIZE = 0xD00                   # the security code, at IP.BIN + 0x100
AREA_SIZE = 0x20                   # one area code block per area symbol
IP_LOAD = 0x06002000               # where the boot ROM puts IP.BIN


# IP.BIN -----------------------------------------------------------------

def coff_section(path, size):
    """The raw bytes of the one section of the given size in a Hitachi
    SH COFF object (Sega's SYS_*.O): file header 20 bytes, then the
    optional header, then 40-byte section headers."""
    with open(path, "rb") as f:
        data = f.read()
    nscns, = struct.unpack(">H", data[2:4])
    opthdr, = struct.unpack(">H", data[16:18])
    found = []
    for i in range(nscns):
        h = 20 + opthdr + 40 * i
        s_size, s_scnptr = struct.unpack(">II", data[h + 16:h + 24])
        if s_size == size and s_scnptr:
            found.append(data[s_scnptr:s_scnptr + size])
    if len(found) != 1:
        sys.exit("%s: expected one section of 0x%X bytes" % (path, size))
    return found[0]


def text(s, n):
    """s as n bytes of ASCII, space padded."""
    b = s.encode("ascii")
    if len(b) > n:
        sys.exit("header field too long (%d > %d): %r" % (len(b), n, s))
    return b.ljust(n, b" ")


def initial_program(target):
    """The application initial program: the boot ROM runs it after the
    area codes. It only jumps to the first program, which the boot ROM
    has loaded but not started.

        mov.l  @(1,pc),r0   ; r0 = the literal 8 bytes on
        jmp    @r0
        nop                 ; delay slot
        nop                 ; pads the literal to a long boundary
        .long  target
    """
    return struct.pack(">HHHHI", 0xD001, 0x402B, 0x0009, 0x0009, target)


def build_ip(args):
    sec = coff_section(os.path.join(args.sys_dir, "SYS_SEC.O"), SEC_SIZE)
    areas = b""
    for a in args.areas:
        path = os.path.join(args.sys_dir, "SYS_ARE%s.O" % a)
        if not os.path.exists(path):
            sys.exit("no area code for %r: %s" % (a, path))
        areas += coff_section(path, AREA_SIZE)
    aip = initial_program(args.first_addr)
    body = 0x100 + SEC_SIZE + len(areas) + len(aip)
    # the area codes and the initial program run from 06002E00H on, so
    # the program must start on a long boundary; it does: 0xE00 + 0x20n
    ip_size = max(0x1000, (body + 0xFF) & ~0xFF)
    today = datetime.date.today().strftime("%Y%m%d")
    hdr = b"".join([
        text("SEGA SEGASATURN", 16),       # 00 hardware identifier
        text("SEGA TP HODE", 16),          # 10 maker
        text("HODESAT", 10),               # 20 product number
        text("V0.001", 6),                 # 2A version
        text(today, 8),                    # 30 release date
        text("CD-1/1", 8),                 # 38 device information
        text(args.areas, 16),              # 40 area symbols
        text("J", 16),                     # 50 peripherals: control pad
        text(args.title, 112),             # 60 game title
        bytes(16),                         # D0 reserved
        struct.pack(">IIII", ip_size, 0,   # E0 IP size, reserved,
                    0, 0),                 #    stacks: 0 is the default
        struct.pack(">II", args.first_addr, 0),  # F0 1st read address, size
        bytes(8),                          # F8 reserved
    ])
    assert len(hdr) == 0x100
    ip = hdr + sec + areas + aip
    return ip.ljust(ip_size, b"\0")


# ISO 9660 ---------------------------------------------------------------

def both16(v):
    return struct.pack("<H", v) + struct.pack(">H", v)


def both32(v):
    return struct.pack("<I", v) + struct.pack(">I", v)


def dir_date(t):
    return struct.pack("7B", t.year - 1900, t.month, t.day, t.hour,
                       t.minute, t.second, 0)


def vol_date(t):
    return t.strftime("%Y%m%d%H%M%S00").encode("ascii") + b"\0"


def dir_record(name, lba, size, is_dir, t):
    rec = struct.pack("<BB", 0, 0) + both32(lba) + both32(size) + \
        dir_date(t) + struct.pack("<BBB", 2 if is_dir else 0, 0, 0) + \
        both16(1) + struct.pack("<B", len(name)) + name
    if len(rec) % 2:
        rec += b"\0"
    return bytes([len(rec)]) + rec[1:]


def iso_name(name):
    """A level 1 file identifier: 8.3, upper case, d-characters."""
    base, _, ext = name.upper().partition(".")
    ok = set("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")
    if not (1 <= len(base) <= 8 and len(ext) <= 3 and
            set(base) <= ok and set(ext) <= ok):
        sys.exit("not an ISO 9660 level 1 name: %r" % name)
    return (base + "." + ext + ";1").encode("ascii")


def sectors(n):
    return (n + SECTOR - 1) // SECTOR


def build_iso(args, ip, files):
    """files: [(name, path)]; the first program comes first by its
    name, 0.BIN, which sorts before every other identifier."""
    t = datetime.datetime.now().replace(microsecond=0)
    entries = sorted((iso_name(n), p) for n, p in files)
    if entries[0][0] != b"0.BIN;1":
        sys.exit("0.BIN must sort first in the root directory")
    # directory records, never crossing a sector boundary
    names = [b"\0", b"\1"] + [e[0] for e in entries]
    dir_sectors = 1
    used = 0
    for n in names:
        size = len(dir_record(n, 0, 0, False, t))
        if used + size > SECTOR:
            dir_sectors += 1
            used = 0
        used += size
    pvd_lba, term_lba, lpath_lba, mpath_lba, root_lba = 16, 17, 18, 19, 20
    lba = root_lba + dir_sectors
    layout = []
    for name, path in entries:
        size = len(path) if isinstance(path, bytes) else os.path.getsize(path)
        layout.append((name, path, lba, size))
        lba += max(1, sectors(size))
    # the image is padded to args.min_sectors: the boot ROM reads ahead,
    # and a disc that ends just past its first program is not booted
    total = max(lba, args.min_sectors)
    root_size = dir_sectors * SECTOR

    root = bytearray()
    sector_used = 0
    recs = [dir_record(b"\0", root_lba, root_size, True, t),
            dir_record(b"\1", root_lba, root_size, True, t)] + \
        [dir_record(n, l, s, False, t) for n, _, l, s in layout]
    for r in recs:
        if sector_used + len(r) > SECTOR:
            root += bytes(SECTOR - sector_used)
            sector_used = 0
        root += r
        sector_used += len(r)
    root += bytes(root_size - len(root))

    path_l = struct.pack("<BBIH", 1, 0, root_lba, 1) + b"\0\0"
    path_m = struct.pack(">BBIH", 1, 0, root_lba, 1) + b"\0\0"
    root_rec = dir_record(b"\0", root_lba, root_size, True, t)
    assert len(root_rec) == 34

    def a(s, n):
        return text(s, n)

    pvd = b"".join([
        b"\x01CD001\x01\x00",
        a("SEGA SEGASATURN", 32),          # system identifier
        a(args.volume, 32),                # volume identifier
        bytes(8),
        both32(total),                     # volume space size
        bytes(32),
        both16(1), both16(1),              # volume set size, sequence
        both16(SECTOR),                    # logical block size
        both32(len(path_l)),               # path table size
        struct.pack("<II", lpath_lba, 0),
        struct.pack(">II", mpath_lba, 0),
        root_rec,
        a(args.volume, 128),               # volume set identifier
        a("", 128), a("", 128),            # publisher, data preparer
        a("HODE SATURN PORT", 128),        # application
        a("CPY.TXT", 37),                  # copyright, abstract and
        a("ABS.TXT", 37),                  # bibliographic files: the
        a("BIB.TXT", 37),                  # boot ROM wants all three
        vol_date(t), vol_date(t),          # created, modified
        b"0" * 16 + b"\0", b"0" * 16 + b"\0",  # expires, effective: none
        b"\x01\x00",                       # file structure version
    ])
    pvd = pvd.ljust(SECTOR, b"\0")
    term = b"\xffCD001\x01".ljust(SECTOR, b"\0")

    with open(args.out, "wb") as f:
        f.write(ip.ljust(SYSTEM_AREA, b"\0"))
        f.write(pvd)
        f.write(term)
        f.write(path_l.ljust(SECTOR, b"\0"))
        f.write(path_m.ljust(SECTOR, b"\0"))
        f.write(root)
        for name, path, l, size in layout:
            assert f.tell() == l * SECTOR
            if isinstance(path, bytes):
                data = path
            else:
                with open(path, "rb") as src:
                    data = src.read()
            f.write(data)
            f.write(bytes(max(1, sectors(size)) * SECTOR - size))
        f.write(bytes((total - lba) * SECTOR))
    return total, layout


def main():
    ap = argparse.ArgumentParser(description="Build a Saturn disc image.")
    ap.add_argument("--first", required=True,
                    help="the first program, written as 0.BIN")
    ap.add_argument("--out", required=True, help="the .iso to write")
    ap.add_argument("--file", action="append", default=[],
                    metavar="NAME=PATH", help="another file in the root")
    ap.add_argument("--dir", action="append", default=[],
                    help="every file of DIR, flat in the root")
    ap.add_argument("--title", default="HEART OF DARKNESS - HODE PORT")
    ap.add_argument("--volume", default="HODE_SAT")
    ap.add_argument("--areas", default=AREAS,
                    help="area symbols: J Japan, T Asia, U Americas, "
                         "E Europe")
    ap.add_argument("--first-addr", default="06004000",
                    type=lambda s: int(s, 16),
                    help="where the first program loads and starts, hex")
    ap.add_argument("--sys-dir", default=SYS_DIR,
                    help="Saturn Orbit's IP library: SYS_SEC.O, SYS_ARE?.O")
    ap.add_argument("--ip-out", help="also write IP.BIN here")
    ap.add_argument("--min-sectors", type=int, default=1024,
                    help="pad the image to this many sectors")
    args = ap.parse_args()

    ip = build_ip(args)
    if args.ip_out:
        with open(args.ip_out, "wb") as f:
            f.write(ip)
    files = [("0.BIN", args.first)]
    # Sega's disc format names a copyright, an abstract and a
    # bibliographic file in the volume descriptor, and the boot ROM does
    # not boot a disc without them; written here unless given
    standard = {
        "CPY.TXT": b"Heart of Darkness on the Sega Saturn: a port of hode.\r\n",
        "ABS.TXT": b"NOT Abstracted\r\n",
        "BIB.TXT": b"NOT Bibliographic\r\n",
    }
    for spec in args.file:
        name, sep, path = spec.partition("=")
        if not sep:
            sys.exit("--file wants NAME=PATH: %r" % spec)
        files.append((name, path))
    for d in args.dir:
        for name in sorted(os.listdir(d)):
            path = os.path.join(d, name)
            if os.path.isfile(path):
                files.append((name, path))
    given = set(n.upper() for n, _ in files)
    for name, text_ in sorted(standard.items()):
        if name not in given:
            files.append((name, text_))
    seen = set()
    for name, _ in files:
        if name.upper() in seen:
            sys.exit("two files named %s" % name)
        seen.add(name.upper())
    total, layout = build_iso(args, ip, files)
    cue = os.path.splitext(args.out)[0] + ".cue"
    with open(cue, "w", newline="\r\n") as f:
        f.write('FILE "%s" BINARY\n' % os.path.basename(args.out))
        f.write("  TRACK 01 MODE1/2048\n")
        f.write("    INDEX 01 00:00:00\n")
    print("IP.BIN %d bytes, first program at %08X" % (len(ip),
                                                      args.first_addr))
    print("%s: %d sectors, %d files; %s" % (args.out, total, len(layout),
                                            cue))
    return 0


if __name__ == "__main__":
    sys.exit(main())
