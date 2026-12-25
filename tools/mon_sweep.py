#!/usr/bin/env python3
"""
mon_sweep.py -- run hode_mon over the whole game, write the numbers up.

Runs one hode_mon process per measurement:

    every level x checkpoint, preload=all   upstream PC loading
    every level x checkpoint, preload=none  per-screen loading
    every level, preload=none, visit-screens  each screen's load cost
    every cutscene 0-49                      read rate and heap
    the attract demo

keeps each raw report under build/mon/reports/, and renders
docs/measurements.txt, which is generated: change this script, not the
document. What each figure means is docs/hode_mon.txt.

Usage:
    py -3.10 tools/mon_sweep.py              everything
    py -3.10 tools/mon_sweep.py --quick      checkpoint 0 only, no PAFs
    py -3.10 tools/mon_sweep.py --exe PATH --data PATH --frames N
"""

import argparse
import os
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_EXE = os.path.join(ROOT, "build", "mon", "Release", "hode_mon.exe")
DEFAULT_DATA = os.path.join(ROOT, "src", "ASSETS")
REPORTS = os.path.join(ROOT, "build", "mon", "reports")
DOC = os.path.join(ROOT, "docs", "measurements.txt")
RECORDINGS = os.path.join(ROOT, "recordings")

SATURN_RAM = 2 * 1024 * 1024
CD_2X = 300 * 1024          # bytes per second, mode 1, double speed
MAX_PAFS = 50


# Running -----------------------------------------------------------------

def parse(text):
    """Report lines are 'TAG key=value ...'. Returns {tag: [dict, ...]}."""
    out = {}
    for line in text.splitlines():
        parts = line.split()
        if not parts or not parts[0].isupper():
            continue
        fields = {}
        for p in parts[1:]:
            k, sep, v = p.partition("=")
            if sep:
                fields[k] = int(v) if v.lstrip("-").isdigit() else v
        out.setdefault(parts[0], []).append(fields)
    return out


def run(args, name, extra):
    report = os.path.join(REPORTS, name + ".txt")
    cmd = [args.exe, "--datapath=" + args.data, "--savepath=" + REPORTS,
           "--report=" + report] + extra
    try:
        proc = subprocess.run(cmd, capture_output=True, text=True,
                              timeout=args.timeout)
        code = proc.returncode
        err = proc.stderr
    except subprocess.TimeoutExpired:
        code, err = "timeout", ""
    text = open(report, encoding="ascii", errors="replace").read() \
        if os.path.exists(report) else ""
    rep = parse(text)
    if "RESULT" not in rep:
        # A crash leaves no RESULT line; record why.
        rep["RESULT"] = [{"status": "crash:%s" % code}]
    if err.strip():
        with open(report, "a", encoding="ascii", errors="replace") as fp:
            tail = err.strip().splitlines()[-5:]
            fp.write("STDERR " + " | ".join(tail) + "\n")
    return rep


def one(rep, tag, key, default=0):
    rows = rep.get(tag)
    return rows[0].get(key, default) if rows else default


# Formatting --------------------------------------------------------------

def kb(n):
    return "%d" % ((n + 512) // 1024) if isinstance(n, int) else "-"


def table(headers, rows, indent=3):
    """+---+ table, header row then +===+, numeric columns right-aligned."""
    cells = [[str(c) for c in r] for r in rows]
    widths = [len(h) for h in headers]
    for r in cells:
        for i, c in enumerate(r):
            widths[i] = max(widths[i], len(c))
    pad = " " * indent
    border = pad + "+" + "+".join("-" * (w + 2) for w in widths) + "+"
    header_border = border.replace("-", "=")

    def line(r, numeric):
        out = []
        for i, c in enumerate(r):
            right = numeric and c.lstrip("-").replace(".", "").isdigit()
            cell = c.rjust(widths[i]) if right else c.ljust(widths[i])
            out.append(" " + cell + " ")
        return pad + "|" + "|".join(out) + "|"

    lines = [border, line(headers, False), header_border]
    lines += [line(r, True) for r in cells]
    lines.append(border)
    return "\n".join(lines)


def para(text, indent=3, width=72):
    words, lines, cur = text.split(), [], ""
    for w in words:
        if cur and len(" " * indent + cur + " " + w) > width:
            lines.append(" " * indent + cur)
            cur = w
        else:
            cur = (cur + " " + w) if cur else w
    if cur:
        lines.append(" " * indent + cur)
    return "\n".join(lines)


# The sweep ---------------------------------------------------------------

def sweep(args):
    os.makedirs(REPORTS, exist_ok=True)
    listing = parse(subprocess.run(
        [args.exe, "--datapath=" + args.data, "--savepath=" + REPORTS,
         "--list"],
        capture_output=True, text=True).stdout)
    levels = listing.get("LEVEL", [])
    if not levels:
        sys.exit("hode_mon --list returned no levels; check --exe and --data")

    res = {"levels": levels, "cp": {}, "visit": {}, "analyze": {},
           "paf": {}, "demo": None, "fixed": None}
    t0 = time.time()
    for lv in levels:
        name, count = lv["name"], lv["checkpoints"]
        for cp in range(1 if args.quick else count):
            for mode in ("all", "none"):
                rep = run(args, "%s_cp%02d_%s" % (name, cp, mode),
                          ["--level=" + name, "--checkpoint=%d" % cp,
                           "--preload=" + mode, "--frames=%d" % args.frames])
                res["cp"][(name, cp, mode)] = rep
                if res["fixed"] is None and "SIZEOF" in rep:
                    res["fixed"] = rep
            print("  %s checkpoint %d  %.0fs" % (name, cp, time.time() - t0),
                  flush=True)
        res["visit"][name] = run(args, "%s_visit" % name,
                                 ["--level=" + name, "--preload=none",
                                  "--visit-screens=%d" % args.visit])
        print("  %s visit  %.0fs" % (name, time.time() - t0), flush=True)
        res["analyze"][name] = run(args, "%s_analyze" % name,
                                   ["--level=" + name, "--analyze",
                                    "--visit-screens=%d" % args.analyze])
    if not args.quick:
        for num in range(MAX_PAFS):
            rep = run(args, "paf%02d" % num, ["--paf=%d" % num, "--arena"])
            status = one(rep, "RESULT", "status")
            if status in ("paf_unavailable", "bad_paf"):
                continue
            res["paf"][num] = rep
            print("  paf %d %s  %.0fs" % (num, status, time.time() - t0),
                  flush=True)
    res["demo"] = run(args, "demo", ["--demo", "--frames=0", "--sound-cache"])
    # Every replay twice: as upstream loads, then as hode_pc loads -
    # every sample at the start, backgrounds per screen and evicted -
    # with freed memory poisoned, inside the memory box. Same trace
    # hash = same game.
    res["replays"] = []
    evict = ["--preload=pcm", "--evict", "--poison", "--sound-cache",
             "--arena"]
    res["replays"].append(("HOD.DEM", res["demo"],
                           run(args, "demo_evict",
                               ["--demo", "--frames=0"] + evict)))
    if os.path.isdir(RECORDINGS):
        for f in sorted(os.listdir(RECORDINGS)):
            if not f.lower().endswith(".dem"):
                continue
            path = os.path.join(RECORDINGS, f)
            stem = os.path.splitext(f)[0]
            plain = run(args, "rec_" + stem,
                        ["--replay=" + path, "--analyze", "--sound-cache"])
            evicted = run(args, "rec_%s_evict" % stem,
                          ["--replay=" + path] + evict)
            res["replays"].append((f, plain, evicted))
            print("  replay %s  %.0fs" % (f, time.time() - t0), flush=True)
    return res


# The document ------------------------------------------------------------

def level_rows(res):
    rows = []
    for lv in res["levels"]:
        name = lv["name"]
        cps = sorted(cp for (n, cp, m) in res["cp"] if n == name and m == "all")
        if not cps:
            continue
        def peak(mode):
            vals = [one(res["cp"][(name, cp, mode)], "RESULT", "heap_peak")
                    for cp in cps]
            vals = [v for v in vals if isinstance(v, int)]
            return max(vals) if vals else "-"
        def largest(mode):
            vals = [one(res["cp"][(name, cp, mode)], "RESULT", "largest")
                    for cp in cps]
            vals = [v for v in vals if isinstance(v, int)]
            return max(vals) if vals else "-"
        fails = sum(1 for cp in cps for m in ("all", "none")
                    if one(res["cp"][(name, cp, m)], "RESULT", "status")
                    != "ok")
        rows.append([name, len(cps), kb(peak("all")), kb(peak("none")),
                     kb(largest("none")), fails])
    return rows


def checkpoint_rows(res):
    rows = []
    for (name, cp, mode) in sorted(res["cp"]):
        if mode != "none":
            continue
        a, n = res["cp"][(name, cp, "all")], res["cp"][(name, cp, "none")]
        rows.append([name, cp,
                     kb(one(a, "RESULT", "heap_peak", "-")),
                     kb(one(n, "RESULT", "heap_peak", "-")),
                     kb(one(n, "LOAD_IO", "LVL_bytes", "-")),
                     kb(one(n, "LOAD_IO", "SSS_bytes", "-")),
                     sum(one(n, "LOAD_IO", k, 0)
                         for k in ("LVL_seeks", "SSS_seeks", "MST_seeks")),
                     one(n, "RESULT", "status")])
    return rows


def visit_rows(res):
    rows = []
    for name, rep in res["visit"].items():
        screens = rep.get("SCREEN", [])
        prev = one(rep, "LOAD", "heap_live", 0)
        max_delta = max_lvl = max_sss = 0
        loads = 0
        for s in screens:
            delta = s.get("heap_live", prev) - prev
            prev = s.get("heap_live", prev)
            if s.get("lvl_bytes", 0) or s.get("sss_bytes", 0):
                loads += 1
            max_delta = max(max_delta, delta)
            max_lvl = max(max_lvl, s.get("lvl_bytes", 0))
            max_sss = max(max_sss, s.get("sss_bytes", 0))
        rows.append([name, loads, kb(one(rep, "LOAD", "heap_live", "-")),
                     kb(max_delta), kb(max_lvl), kb(max_sss),
                     kb(one(rep, "RESULT", "heap_peak", "-")),
                     one(rep, "RESULT", "status")])
    return rows


def paf_rows(res):
    rows = []
    for num, rep in sorted(res["paf"].items()):
        p = rep.get("PAF", [{}])[0]
        dur = p.get("duration_ms", 0)
        rows.append([num, p.get("frames_played", "-"), p.get("frame_ms", "-"),
                     "%.1f" % (dur / 1000.0), kb(p.get("bytes", "-")),
                     kb(p.get("avg_bps", "-")), kb(p.get("peak_1s_bytes", "-")),
                     kb(p.get("max_frame_bytes", "-")),
                     kb(one(rep, "RESULT", "heap_peak", "-")),
                     one(rep, "RESULT", "status")])
    return rows


def window(rep, model, name):
    for w in rep.get("WINDOW", []):
        if w.get("model") == model and w.get("name") == name:
            return w
    return {}


def work_rows(res):
    rows = []
    for name, rep in res["analyze"].items():
        f = rep.get("LEVELFIXED", [{}])[0]
        d = lambda w: kb(window(rep, "derived", w).get("work", "-"))
        rows.append([name, kb(f.get("fixed_no_sprites", "-")),
                     kb(f.get("sprites", "-")),
                     kb(window(rep, "lists", "all4").get("work", "-")),
                     d("cur"), d("lr"), d("all4")])
    return rows


def sound_rows(res):
    rows = []
    for name, rep in res["analyze"].items():
        g = rep.get("LEVELGLOBAL", [{}])[0]
        d = lambda w, k: kb(window(rep, "derived", w).get(k, "-"))
        rows.append([name,
                     kb(window(rep, "lists", "all4").get("sound8", "-")),
                     d("cur", "sound8"), d("lr", "sound8"), d("all4", "sound8"),
                     d("lr", "sound_sss"),
                     kb(g.get("pcm16", 0) // 2 if g else "-")])
    return rows


def move_rows(res):
    rows = []
    for name, rep in res["analyze"].items():
        w = window(rep, "derived", "lr")
        total = w.get("move_bytes", 0)
        rows.append([name, kb(w.get("move_bg_max", "-")),
                     kb(w.get("move_spr_max", "-")),
                     kb(w.get("move_pcm_max", "-")), kb(total),
                     "%.1f" % (total / float(CD_2X))])
    return rows


def check_rows(res):
    rows = []
    for name, rep in res["analyze"].items():
        f = rep.get("LEVELFIXED", [{}])[0]
        infos = rep.get("SCREENINFO", [])
        visited = [s for s in infos if s.get("frames", 0) > 0]
        avg = lambda k: ("%.0f" % (sum(s.get(k, 0) for s in visited)
                                   / float(len(visited)))) if visited else "-"
        big = rep.get("BIGPCM", [{}])[0]
        rows.append([name, f.get("pcm_count", "-"), avg("listed"),
                     avg("derived"), avg("observed"),
                     len(rep.get("MISSEDNUM", [])),
                     sum(s.get("observed_underived", 0) for s in infos),
                     kb(big.get("pcm16", 0) // 2) if big else "-",
                     "%.1f" % (big.get("ms", 0) / 1000.0) if big else "-"])
    return rows


def replay_rows(res):
    rows = []
    for name, plain, evicted in res.get("replays", []):
        p = plain.get("REPLAY", [{}])[0]
        e = evicted.get("REPLAY", [{}])[0]
        run_ = plain.get("RUN", [{}])[0]
        frames = p.get("frames", 0)
        if p.get("expected", 0):
            checked = "%d" % (p.get("checked", 0) - p.get("mismatches", 0))
        else:
            checked = "-"
        same = "yes" if (p.get("trace_hash") and p.get("trace_hash")
                         == e.get("trace_hash")
                         and e.get("mismatches", 0) == 0) else "NO"
        level = run_.get("name", "rock" if name == "HOD.DEM" else "-")
        cp = run_.get("checkpoint", "-")
        rows.append([name if len(name) <= 30 else name[:27] + "...",
                     level, cp, frames, checked, same,
                     kb(one(evicted, "RESULT", "heap_peak", "-"))])
    return rows


def cache_line(rep, capacity):
    for c in rep.get("CACHE", []):
        if c.get("capacity") == capacity:
            return c
    return None


def cache_rows(res, capacity):
    rows = []
    for name, plain, evicted in res.get("replays", []):
        c = cache_line(plain, capacity)
        if not c:
            continue
        secs = one(plain, "RESULT", "clock_ms", 0) / 1000.0
        rows.append([name if len(name) <= 30 else name[:27] + "...",
                     "%.0f" % secs, c["starts"], c["misses"],
                     kb(c["copied"]), kb(c["max_frame_copied"]),
                     c["frames_with_miss"], kb(c["peak_in_use"]),
                     c["overflow_ticks"]])
    return rows


def peak_rows(res):
    """What was playing at each replay's in-use peak (PEAKSET), as
    converted: sample count, how many stereo, the largest, the
    total."""
    rows = []
    for name, plain, _ in res.get("replays", []):
        ps = one(plain, "PEAKSET", "samples", "")
        if not ps:
            continue
        sizes = []
        stereo = 0
        for item in str(ps).split(","):
            _, size, kind = item.split(":")
            if int(size):
                sizes.append(int(size))
                stereo += kind == "s"
        rows.append([name if len(name) <= 30 else name[:27] + "...",
                     len(sizes), stereo, kb(max(sizes)), kb(sum(sizes))])
    return rows


def cache_size_rows(res):
    rows = []
    for cap in (256 * 1024, 512 * 1024, 1024 * 1024):
        lines = [cache_line(p, cap) for _, p, _ in res.get("replays", [])]
        lines = [c for c in lines if c]
        if not lines:
            continue
        rows.append(["%d KB" % (cap // 1024),
                     sum(c["misses"] for c in lines),
                     kb(sum(c["copied"] for c in lines)),
                     kb(max(c["max_frame_copied"] for c in lines)),
                     sum(c["overflow_ticks"] for c in lines)])
    return rows


def heard_by_level(res):
    """Merges the samples heard per screen across every recording of a
    level (SEEN lines from hode_mon --replay --analyze)."""
    levels = {}
    for name, plain, _ in res.get("replays", []):
        if name == "HOD.DEM" or "SEEN" not in plain:
            continue
        level = plain.get("RUN", [{}])[0].get("name")
        lv = levels.setdefault(level, {"recordings": 0, "seen": {},
                                       "pcm": {}, "grid": {}})
        lv["recordings"] += 1
        for p in plain.get("PCM", []):
            lv["pcm"][p["num"]] = p["pcm16"]
        for s in plain.get("SCREENINFO", []):
            lv["grid"][s["screen"]] = [s.get(k, 255) for k in
                                       ("top", "right", "bottom", "left")]
        for s in plain.get("SEEN", []):
            pcms = str(s.get("pcms", "-"))
            nums = set() if pcms == "-" else {int(x) for x in pcms.split(",")}
            lv["seen"].setdefault(s["screen"], set()).update(nums)
    return levels


def heard_window(lv, screen, dirs):
    out = {screen}
    for i in dirs:
        t = lv["grid"].get(screen, [255] * 4)[i]
        if t != 255 and t in lv["grid"]:
            out.add(t)
    return out


def heard_rows(res):
    rows = []
    windows = {"cur": (), "lr": (1, 3), "all4": (0, 1, 2, 3)}
    for level, lv in sorted(heard_by_level(res).items()):
        heard = set().union(*lv["seen"].values()) if lv["seen"] else set()
        size8 = lambda nums: sum(lv["pcm"].get(p, 0) for p in nums) // 2
        worst = {}
        for wname, dirs in windows.items():
            best = 0
            for s in lv["seen"]:
                nums = set()
                for w in heard_window(lv, s, dirs):
                    nums |= lv["seen"].get(w, set())
                best = max(best, size8(nums))
            worst[wname] = best
        rows.append([level, lv["recordings"],
                     "%d/%d" % (len(lv["seen"]), len(lv["grid"])),
                     "%d/%d" % (len(heard), len(lv["pcm"])),
                     kb(size8(heard)), kb(size8(lv["pcm"].keys())),
                     kb(worst["cur"]), kb(worst["lr"]), kb(worst["all4"])])
    return rows


def box_rows(res):
    """Per level, the worst replay in the memory box (evicted runs)."""
    worst = {}
    over = []
    for name, plain, evicted in res.get("replays", []):
        a = evicted.get("ARENA", [{}])[0]
        if not a:
            continue
        level = plain.get("RUN", [{}])[0].get(
            "name", "rock" if name == "HOD.DEM" else "-")
        w = worst.setdefault(level, {"n": 0, "box": 0, "high": 0, "low": 0,
                                     "cart": 0, "size": 0, "over": 0})
        w["n"] += 1
        w["box"] = max(w["box"], a.get("box_peak", 0))
        for p in ("high", "low", "cart"):
            w[p] = max(w[p], a.get(p + "_peak", 0))
        w["size"] = sum(a.get(p + "_size", 0) for p in ("high", "low", "cart"))
        if a.get("overflows", 0):
            w["over"] += 1
            over.append((name, a,
                         plain.get("RUN", [{}])[0].get("cutscenes", 0)))
    rows = []
    for level in sorted(worst):
        w = worst[level]
        rows.append([level, w["n"], kb(w["box"]), kb(w["high"]), kb(w["low"]),
                     kb(w["cart"]), kb(w["size"] - w["box"]), w["over"]])
    return rows, over


def paf_box_peak(res):
    best = (None, 0)
    for num, rep in res.get("paf", {}).items():
        peak = one(rep, "ARENA", "box_peak", 0)
        if peak > best[1]:
            best = (num, peak)
    return best


def render(res, args):
    fixed = res["fixed"] or {}
    sz = fixed.get("SIZEOF", [{}])[0]
    setup = fixed.get("SETUP", [{}])[0]
    out = []
    out.append("SATURN HODE" + " " * 52 + "Port Note")
    out.append("")
    out.append("")
    out.append("HODE_MON MEASUREMENTS".center(72).rstrip())
    out.append("")
    out.append("")
    out.append("Abstract")
    out.append("")
    out.append(para(
        "Memory and CD figures for every level checkpoint, every screen and "
        "every cutscene, measured by hode_mon on the Win32 build. This file "
        "is generated by tools/mon_sweep.py from the reports it keeps in "
        "build/mon/reports/; regenerate it rather than editing it. What "
        "each figure means, and what it leaves out, is hode_mon.txt. Sizes "
        "are KB of 1024 bytes."))
    out.append("")
    out.append("Table of Contents")
    out.append("")
    for t in ("1. Fixed Costs", "2. Level Start", "3. Screen Loads",
              "4. Cutscenes", "5. Level Start by Checkpoint",
              "6. Smallest Peak", "7. Sound Model Check",
              "8. Replays and the Sound Cache",
              "9. Sounds Heard in Play", "10. The Memory Box",
              "11. Open Questions"):
        out.append("   " + t)
    out.append("")

    out.append("1.  Fixed Costs")
    out.append("")
    out.append(para(
        "Allocated before any level or cutscene: the Game object and what "
        "SETUP.DAT loads. The Saturn has %d KB of work RAM in all, before "
        "the executable itself." % (SATURN_RAM // 1024)))
    out.append("")
    out.append(table(["Item", "KB"], [
        ["sizeof(Game)", kb(sz.get("Game", "-"))],
        ["sizeof(Resource)", kb(sz.get("Resource", "-"))],
        ["sizeof(Video)", kb(sz.get("Video", "-"))],
        ["sizeof(PafPlayer)", kb(sz.get("PafPlayer", "-"))],
        ["heap after setup", kb(setup.get("heap_live", "-"))],
        ["blocks after setup", setup.get("heap_blocks", "-")],
    ]))
    out.append("")

    out.append("2.  Level Start")
    out.append("")
    out.append(para(
        "Peak heap per level, the worst of its checkpoints, with Andy idle "
        "for %d frames after the start. preload=all is upstream's PC "
        "loading: every background and every sound decompressed at level "
        "start. preload=none loads backgrounds and sounds as screens are "
        "entered. Largest is the largest single block under "
        "preload=none." % args.frames))
    out.append("")
    out.append(table(["Level", "Checkpoints", "Peak all", "Peak none",
                      "Largest", "Failed runs"], level_rows(res)))
    out.append("")

    out.append("3.  Screen Loads")
    out.append("")
    out.append(para(
        "preload=none from checkpoint 0, Andy moved to every screen in "
        "turn, %d frames each. Nothing upstream frees a screen's data when "
        "Andy leaves it, so the heap only grows; Max step is the most one "
        "screen added. LVL and SSS are the most read for one "
        "screen." % args.visit))
    out.append("")
    out.append(table(["Level", "Loads", "Start", "Max step", "Max LVL",
                      "Max SSS", "Peak", "Status"], visit_rows(res)))
    out.append("")

    out.append("4.  Cutscenes")
    out.append("")
    if res["paf"]:
        out.append(para(
            "Every cutscene HOD.PAF holds, played to the end. Avg and Peak "
            "1s are KB/s; a double-speed CD delivers about %d KB/s. Max "
            "frame is the most read for one frame after the first; the "
            "first frame's reads are the header and preload. Heap is the "
            "peak with nothing but setup loaded." % (CD_2X // 1024)))
        out.append("")
        out.append(table(["PAF", "Frames", "ms", "Seconds", "KB", "Avg",
                          "Peak 1s", "Max frame", "Heap", "Status"],
                         paf_rows(res)))
    else:
        out.append(para("Not run (--quick)."))
    out.append("")

    out.append("5.  Level Start by Checkpoint")
    out.append("")
    out.append(para(
        "Peak heap under each strategy, and what preload=none read before "
        "the first frame: KB from LVL and SSS, and seeks - reads not "
        "contiguous with the previous one - across LVL, SSS and MST."))
    out.append("")
    out.append(table(["Level", "Cp", "Peak all", "Peak none", "LVL",
                      "SSS", "Seeks", "Status"], checkpoint_rows(res)))
    out.append("")

    out.append("6.  Smallest Peak")
    out.append("")
    out.append(para(
        "What a level needs if only a window of screens around Andy is "
        "resident (hode_mon --analyze, hode_mon.txt 3), with samples "
        "kept apart from work RAM, as they are when the sound chip mixes "
        "from its own 512 KB. Two models of a screen's needs: lists is "
        "upstream's preload lists, with every sprite resident for the "
        "whole level; derived is the screen's own sprites and the samples "
        "they, the screen's background and the level-wide ambience can "
        "start. cur is the current screen; lr adds left and right; all4 "
        "adds top and bottom."))
    out.append("")
    out.append(para(
        "Work RAM, KB: everything but samples. Base is what the level "
        "holds besides backgrounds, sprites and samples - setup, monster "
        "scripts, sound tables. With the 4 MB cartridge, work RAM is "
        "6144 KB less the code (sh2_size.txt)."))
    out.append("")
    out.append(table(["Level", "Base", "All sprites", "lists all4",
                      "cur", "lr", "all4"], work_rows(res)))
    out.append("")
    out.append(para(
        "Sound RAM, KB of 8-bit samples at 22 kHz, the worst window of "
        "the level, against 512 KB. lr SSS is the same window in the SSS "
        "file's own form. Global is the level-wide ambience alone."))
    out.append("")
    out.append(table(["Level", "lists all4", "cur", "lr", "all4",
                      "lr SSS", "Global"], sound_rows(res)))
    out.append("")
    out.append(para(
        "The most one move to a neighbouring screen must read from the "
        "disc under derived, lr: backgrounds, sprites and samples in "
        "file form, and at about %d KB/s how long that takes."
        % (CD_2X // 1024)))
    out.append("")
    out.append(table(["Level", "BG", "Sprites", "Sound", "Total",
                      "Seconds"], move_rows(res)))
    out.append("")

    out.append("7.  Sound Model Check")
    out.append("")
    out.append(para(
        "Samples per screen as each model names them, against what was "
        "seen playing, averaged over visited screens. Missed numbers is "
        "sound numbers started on a screen that derived does not name "
        "for it; Missed samples is samples heard on a screen that derived "
        "does not reach for it or a neighbour. Both models add what was "
        "seen, so a miss is in the figures above, but is a sample a "
        "Saturn build would have to be told about. Largest is the "
        "level's longest sample, as 8-bit KB and seconds."))
    out.append("")
    out.append(table(["Level", "Samples", "Listed", "Derived", "Seen",
                      "Missed nums", "Missed samples", "Largest",
                      "Seconds"], check_rows(res)))
    out.append("")

    out.append("8.  Replays and the Sound Cache")
    out.append("")
    out.append(para(
        "HOD.DEM, the game's attract demo, and every recording in "
        "recordings/ (recording.txt), each replayed twice: as upstream "
        "loads, and as hode_pc loads - every sample at the start, "
        "backgrounds as Andy reaches them and evicted - with freed memory "
        "poisoned (hode_mon --preload=pcm --evict --poison). Checked "
        "is frames whose state matched the recording, out of Frames; "
        "the demo carries no checksums. Same says whether the two "
        "replays produced the same trace hash - the same game, frame "
        "for frame. Peak is the evicted replay's heap peak, KB."))
    out.append("")
    out.append(table(["Replay", "Level", "Cp", "Frames", "Checked",
                      "Same", "Peak"], replay_rows(res)))
    out.append("")
    out.append(para(
        "Sound RAM as a cache (hode_mon --sound-cache, residency.txt 3): "
        "samples as converted (samples.txt) copied into sound RAM when a "
        "sound starts, the "
        "least recently used not in use evicted. Per replay at 512 KB: "
        "Starts is samples starting, Misses those not already in sound "
        "RAM, Copied the KB copied in all, Max frame the most copied in "
        "one 80 ms frame, Miss frames the frames with any copy, In use "
        "the most sample data playing at once, and Over the times that "
        "alone exceeded 512 KB."))
    out.append("")
    out.append(table(["Replay", "Seconds", "Starts", "Misses", "Copied",
                      "Max frame", "Miss frames", "In use", "Over"],
                     cache_rows(res, 512 * 1024)))
    out.append("")
    out.append(para("The same replays at three sound RAM sizes, summed: "
                    "misses, KB copied, and the most copied in a frame."))
    out.append("")
    out.append(table(["Size", "Misses", "Copied", "Max frame", "Over"],
                     cache_size_rows(res)))
    out.append("")
    out.append(para(
        "What was playing at each replay's peak in use, as converted, "
        "KB: samples, how many of them stereo, the largest, and the "
        "total."))
    out.append("")
    out.append(table(["Replay", "Samples", "Stereo", "Largest", "Total"],
                     peak_rows(res)))
    out.append("")

    out.append("9.  Sounds Heard in Play")
    out.append("")
    out.append(para(
        "The samples heard on each screen in the recordings, merged across "
        "every recording of a level, as 8-bit KB at 22 kHz. Screens is "
        "screens visited out of the level's; Samples is samples heard out "
        "of the level's. Heard is all the samples heard anywhere in the level, "
        "against All, every sample it has: what must be stored in work "
        "RAM for the level, if only heard samples are kept. cur, lr and "
        "all4 are the worst screen window's heard samples (section 6), "
        "against 512 KB of sound RAM; neighbours not visited count as "
        "silent, so these grow as recordings cover more screens."))
    out.append("")
    rows = heard_rows(res)
    if rows:
        out.append(table(["Level", "Recordings", "Screens", "Samples",
                          "Heard", "All", "cur", "lr", "all4"], rows))
    else:
        out.append(para("No recordings in recordings/."))
    out.append("")

    out.append("10. The Memory Box")
    out.append("")
    out.append(para(
        "The evicted replays of section 8 run inside the memory box "
        "(arena.txt): every allocation from pools the size of the "
        "Saturn's RAM, headers and fragmentation included, samples as "
        "converted (samples.txt) among them. Per level, the most any one "
        "replay held at once in the box and in each pool, the box's room "
        "left at that worst, and the replays that asked for memory the "
        "box could not give. A pool's peak and the box's need not fall "
        "at the same moment."))
    out.append("")
    rows, over = box_rows(res)
    if rows:
        out.append(table(["Level", "Replays", "Box peak", "High", "Low",
                          "Cart", "Room left", "Overflowed"], rows))
    out.append("")
    for name, a, cutscenes in over:
        out.append(para(
            "%s: %d requests did not fit, the first %s KB, with %s KB free "
            "in the box but no single gap that large.%s" % (
                name, a.get("overflows", 0), kb(a.get("first_overflow", 0)),
                kb(a.get("first_overflow_free", 0)),
                " Its recording plays cutscenes, and its level's row is "
                "its peak." if cutscenes else "")))
        out.append("")
    num, peak = paf_box_peak(res)
    if num is not None:
        out.append(para(
            "A cutscene on its own, with no level loaded, needs at most %s "
            "KB of the box (cutscene %d). Played in a level, its buffers "
            "come on top of the level's." % (kb(peak), num)))
        out.append("")

    out.append("11. Open Questions")
    out.append("")
    for q in (
        "Andy idles at each checkpoint, so a level's heap between "
        "checkpoints is covered only by the screen visit, which does not "
        "run the screen's own scripts the way play does.",
        "Under hode_mon each block in the box also carries hode_mon's "
        "own counting header, so its box figures run a little above "
        "what hode_pc and the Saturn need.",
    ):
        out.append(para(q, indent=6).replace("      ", "   o  ", 1))
    out.append("")
    return "\n".join(out)


def main():
    ap = argparse.ArgumentParser(description="Measure the game with hode_mon.")
    ap.add_argument("--exe", default=DEFAULT_EXE)
    ap.add_argument("--data", default=DEFAULT_DATA)
    ap.add_argument("--frames", type=int, default=300)
    ap.add_argument("--visit", type=int, default=10)
    ap.add_argument("--analyze", type=int, default=40)
    ap.add_argument("--timeout", type=int, default=600)
    ap.add_argument("--quick", action="store_true")
    ap.add_argument("--doc", default=DOC)
    args = ap.parse_args()
    if not os.path.exists(args.exe):
        sys.exit("no %s; build hode_mon Release|x86 first" % args.exe)
    res = sweep(args)
    with open(args.doc, "w", encoding="ascii", newline="\n") as fp:
        fp.write(render(res, args))
    print("wrote", args.doc)


if __name__ == "__main__":
    main()
