#!/usr/bin/env python3
"""Write every level's samples as WAV files, for choosing each one's
Saturn rate by ear (docs/samples.txt).

Runs hode_mon --level=L --wav=OUT for every level, so OUT/<level>/
holds <level>_<num>_<seconds>s[_st].wav - 16-bit 22050 Hz, as the PC
version plays them - and index.csv. Many samples are the same in
several levels; OUT/distinct/ holds one copy of each,
OUT/distinct_sat/ the same samples under the same names as the Saturn
plays them - 8-bit, at the rate pcm8.cpp keeps, written back out as
16-bit 22050 Hz so the two play side by side at the same level - and
OUT/distinct.csv says which levels use each, with its crc for
pcm8.cpp's override table and its loss_db, how much quieter the
converted form is - the samples 11 kHz hurts most. The index gains
two columns from the replay reports tools/mon_sweep.py left in
build/mon/reports, if any: heard_screens, the screens a recording
heard the sample on, and peak_replays, the replays whose
most-playing-at-once moment it was part of. 0 in both means no
recording has heard it. A report whose recording is no longer in
recordings/ is skipped.

For a level that needs samples at 5512 Hz to fit (samples.txt 3),
OUT/<level>_rates/ holds each of its samples three times under one
name - orig/ as the PC plays it, saturn/ as the Saturn plays it now,
at the rate pcm8.cpp keeps, 5k/ at 5512 Hz - all written as 16-bit
22050 Hz. The names start with the sample's rank: the most bytes 5512
Hz saves against 11025 Hz first, whatever rate is kept, so a rank
stays put as choices are made. rates.csv says what each saves and
loses, and two playlists (m3u8, as foobar2000 and
most players read them) list them in rank order: listen_5k.m3u8 the
5512 Hz copies alone, compare.m3u8 each sample's three copies one
after another.

    py -3.10 tools/wav_dump.py [--out build/wav] [--level NAME]
                               [--rates NAME ...]
"""

import argparse
import csv
import glob
import hashlib
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_EXE = os.path.join(ROOT, "build", "mon", "Release", "hode_mon.exe")
DEFAULT_DATA = os.path.join(ROOT, "src", "ASSETS")
DEFAULT_OUT = os.path.join(ROOT, "build", "wav")
REPORTS = os.path.join(ROOT, "build", "mon", "reports")
RECORDINGS = os.path.join(ROOT, "recordings")
LEVELS = ["rock", "fort", "pwr1", "isld", "lava", "pwr2", "lar1", "lar2",
          "dark"]


def fields(line):
    out = {}
    for p in line.split()[1:]:
        k, sep, v = p.partition("=")
        if sep:
            out[k] = v
    return out


def heard(level):
    """{num: screens heard on}, {num: replays in the peak set}, from the
    plain (not _evict) replay reports of this level."""
    screens = {}
    peaks = {}
    pattern = os.path.join(REPORTS, "rec_%s_cp*.txt" % level)
    for path in glob.glob(pattern):
        if path.endswith("_evict.txt"):
            continue
        # a report outlives its recording; count only recordings still
        # in recordings/
        dem = os.path.basename(path)[len("rec_"):-len(".txt")] + ".dem"
        if not os.path.exists(os.path.join(RECORDINGS, dem)):
            continue
        with open(path) as f:
            for line in f:
                if line.startswith("SEEN "):
                    d = fields(line)
                    for n in filter(None, d.get("pcms", "").split(",")):
                        screens.setdefault(int(n), set()).add(d["screen"])
                elif line.startswith("PEAKSET "):
                    d = fields(line)
                    for item in filter(None, d.get("samples", "").split(",")):
                        n = int(item.split(":")[0])
                        peaks[n] = peaks.get(n, 0) + 1
    return {n: len(s) for n, s in screens.items()}, peaks


def dump(args, level):
    cmd = [args.exe, "--datapath=" + args.data, "--savepath=" + args.out,
           "--level=" + level, "--wav=" + args.out]
    r = subprocess.run(cmd, capture_output=True, text=True)
    line = [l for l in r.stdout.splitlines() if l.startswith("WAV ")]
    if r.returncode != 0 or not line:
        sys.stderr.write("%s: hode_mon failed\n%s" % (level, r.stdout[-2000:]))
        return False
    index = os.path.join(args.out, level, "index.csv")
    with open(index, newline="") as f:
        rows = list(csv.reader(f))
    screens, peaks = heard(level)
    rows[0] += ["heard_screens", "peak_replays"]
    for row in rows[1:]:
        n = int(row[0])
        row += [str(screens.get(n, 0)), str(peaks.get(n, 0))]
    with open(index, "w", newline="") as f:
        csv.writer(f).writerows(rows)
    count = len(rows) - 1
    total = sum(int(r[4]) for r in rows[1:])
    sat = sum(int(r[5]) for r in rows[1:])
    quarter = sum(int(r[10]) for r in rows[1:])
    unheard = sum(1 for r in rows[1:] if r[-2] == "0")
    print("%-5s %4d samples  %6d KB as 16-bit  %5d KB converted  "
          "%5d KB at 5.5 kHz  %4d never heard" %
          (level, count, total // 1024, sat // 1024, quarter // 1024,
           unheard))
    return True


def clear_wavs(d):
    """Empty d of WAV files, making it if need be. A file another
    program has open - a player or an editor - cannot go; its name is
    returned, so the copy that would replace it, the same sound, is
    skipped rather than failing the run."""
    os.makedirs(d, exist_ok=True)
    locked = set()
    for f in glob.glob(os.path.join(d, "*.wav")):
        try:
            os.remove(f)
        except PermissionError:
            locked.add(os.path.basename(f))
    if locked:
        print("%s: %d file(s) open elsewhere left as they were" %
              (d, len(locked)))
    return locked


def put(src, d, name, locked):
    if name not in locked:
        shutil.copyfile(src, os.path.join(d, name))


def write_m3u8(path, entries):
    """entries: (seconds, title, relative path), in play order."""
    with open(path, "w", encoding="utf-8", newline="\r\n") as f:
        f.write("#EXTM3U\n")
        for seconds, title, rel in entries:
            f.write("#EXTINF:%d,%s\n" % (round(float(seconds)), title))
            f.write(rel.replace("/", "\\") + "\n")


def rates(args, level):
    """OUT/<level>_rates/: the level's samples ranked by the bytes 5512
    Hz would save, three copies each, rates.csv and the playlists."""
    src = os.path.join(args.out, level)
    index = os.path.join(src, "index.csv")
    if not os.path.exists(index):
        return
    with open(index, newline="") as f:
        rows = list(csv.DictReader(f))
    # the other levels carrying each sample, from the last full run
    others = {}
    dcsv = os.path.join(args.out, "distinct.csv")
    if os.path.exists(dcsv):
        with open(dcsv, newline="") as f:
            for d in csv.DictReader(f):
                lv = sorted(set(u.split(":")[0] for u in d["uses"].split()))
                others[d["crc"]] = [x for x in lv if x != level]
    for r in rows:
        ch = int(r["channels"])
        frames22 = int(r["pcm16_bytes"]) // 2 // ch
        r["b11"] = (frames22 + 1) // 2 * ch
        r["saves"] = r["b11"] - int(r["q_bytes"])
    rows.sort(key=lambda r: (-r["saves"], int(r["num"])))
    out = os.path.join(args.out, level + "_rates")
    dirs = (("orig", ""), ("saturn", "sat"), ("5k", "q"))
    locked = {d: clear_wavs(os.path.join(out, d)) for d, _ in dirs}
    listen = []
    compare = []
    total = sum(r["b11"] for r in rows)
    acc = 0
    with open(os.path.join(out, "rates.csv"), "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["rank", "file", "num", "seconds", "channels",
                    "kb_11k", "kb_5k", "kb_saved", "kb_saved_so_far",
                    "rate_now", "loss_now_db", "loss_5k_db", "crc",
                    "heard_screens", "other_levels"])
        for rank, r in enumerate(rows, 1):
            name = "%03d_%s" % (rank, r["file"])
            for d, sub in dirs:
                put(os.path.join(src, sub, r["file"]), os.path.join(out, d),
                    name, locked[d])
            acc += r["saves"]
            ol = others.get(r["crc"], [])
            w.writerow([rank, name, r["num"], r["seconds"], r["channels"],
                        "%.1f" % (r["b11"] / 1024),
                        "%.1f" % (int(r["q_bytes"]) / 1024),
                        "%.1f" % (r["saves"] / 1024),
                        "%.1f" % (acc / 1024), r["sat_rate"], r["loss_db"],
                        r["q_loss_db"], r["crc"], r["heard_screens"],
                        " ".join(ol)])
            tag = "#%03d %s saves %.1f KB" % (rank, r["file"],
                                              r["saves"] / 1024)
            listen.append((r["seconds"], tag, "5k/" + name))
            for d, _ in dirs:
                compare.append((r["seconds"], "%s [%s]" % (tag, d),
                                d + "/" + name))
    write_m3u8(os.path.join(out, "listen_5k.m3u8"), listen)
    write_m3u8(os.path.join(out, "compare.m3u8"), compare)
    print("%s_rates %d samples  %d KB at 11 kHz, %d KB if all went to "
          "5.5 kHz" % (level, len(rows), total // 1024,
                       (total - acc) // 1024))


def distinct(args, levels):
    """Levels share many samples byte for byte: OUT/distinct/ holds one
    copy of each distinct sample, named after its first level,
    OUT/distinct_sat/ its converted form, and distinct.csv the levels
    and sample numbers that carry it. The per-level converted copies,
    OUT/<level>/sat/ and q/, go once the distinct ones are taken."""
    out = os.path.join(args.out, "distinct")
    out_sat = os.path.join(args.out, "distinct_sat")
    locked = clear_wavs(out)
    locked_sat = clear_wavs(out_sat)
    seen = {}
    order = []
    for level in levels:
        index = os.path.join(args.out, level, "index.csv")
        if not os.path.exists(index):
            continue
        with open(index, newline="") as f:
            rows = list(csv.DictReader(f))
        for row in rows:
            path = os.path.join(args.out, level, row["file"])
            with open(path, "rb") as f:
                data = f.read()
            key = hashlib.md5(data[44:]).hexdigest()
            if key not in seen:
                seen[key] = {"file": row["file"], "seconds": row["seconds"],
                             "channels": row["channels"],
                             "pcm16_bytes": row["pcm16_bytes"],
                             "sat_bytes": row["sat_bytes"],
                             "sat_rate": row["sat_rate"], "crc": row["crc"],
                             "loss_db": row["loss_db"],
                             "uses": [], "heard": 0, "peak": 0}
                order.append(key)
                if row["file"] not in locked:
                    with open(os.path.join(out, row["file"]), "wb") as f:
                        f.write(data)
                put(os.path.join(args.out, level, "sat", row["file"]),
                    out_sat, row["file"], locked_sat)
            e = seen[key]
            e["uses"].append("%s:%s" % (level, row["num"]))
            e["heard"] += int(row.get("heard_screens", 0))
            e["peak"] += int(row.get("peak_replays", 0))
    with open(os.path.join(args.out, "distinct.csv"), "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["file", "seconds", "channels", "pcm16_bytes",
                    "sat_bytes", "sat_rate", "crc", "loss_db", "levels",
                    "heard_screens", "peak_replays", "uses"])
        for key in order:
            e = seen[key]
            w.writerow([e["file"], e["seconds"], e["channels"],
                        e["pcm16_bytes"], e["sat_bytes"], e["sat_rate"],
                        e["crc"], e["loss_db"], len(e["uses"]), e["heard"],
                        e["peak"], " ".join(e["uses"])])
    for level in levels:
        for sub in ("sat", "q"):
            shutil.rmtree(os.path.join(args.out, level, sub),
                          ignore_errors=True)
    total = sum(int(seen[k]["pcm16_bytes"]) for k in order)
    sat = sum(int(seen[k]["sat_bytes"]) for k in order)
    print("distinct %d samples  %6d KB as 16-bit  %6d KB converted" %
          (len(order), total // 1024, sat // 1024))


def main():
    ap = argparse.ArgumentParser(
        description="Dump every level's samples as WAV.")
    ap.add_argument("--exe", default=DEFAULT_EXE)
    ap.add_argument("--data", default=DEFAULT_DATA)
    ap.add_argument("--out", default=DEFAULT_OUT)
    ap.add_argument("--level", choices=LEVELS)
    ap.add_argument("--rates", nargs="*", choices=LEVELS, default=["pwr1"],
                    help="levels to write OUT/<level>_rates/ for")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    levels = [args.level] if args.level else LEVELS
    ok = all([dump(args, lv) for lv in levels])
    for lv in args.rates:
        if lv in levels:
            rates(args, lv)
    if not args.level:
        distinct(args, LEVELS)
    print("wrote %s" % args.out)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
