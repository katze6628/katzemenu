#!/usr/bin/env python3
"""Katze Menu native tracer (PC side).

The menu keeps a table of "which native handlers were called how often" in game memory.  This tool
switches it on, reads it through ps5debug every half second, resolves the addresses to native hashes and
names, and saves everything on this PC (JSON lines + a summary).  Nothing is written on the console.

  python katze_trace.py --host <ps5-ip> watch          idle-baseline, then live log of NEW natives
  python katze_trace.py --host <ps5-ip> watch --baseline 8
  python katze_trace.py --host <ps5-ip> status | on | off | clear

While `watch` runs, type a label + Enter (for example "opened pay n spray") to put a marker in the log;
the summary lists which natives appeared after each marker.  Ctrl-C ends the run and writes the summary.
Requires:  pip install ps5dbg   (the menu must be loaded; start the game, then send KatzeMenu.elf first).
"""
import argparse, bisect, csv, json, os, struct, sys, threading, time
from datetime import datetime

try:
    from ps5dbg import PS5Debug
except ImportError:
    sys.exit("ps5dbg is not installed: pip install ps5dbg")

CTRL_ADDR = 0x9200000000
CTRL_TABLE_PTR = CTRL_ADDR + 0x810
MAGIC = 0x474C4E455A54414B  # "KATZENLG"
HDR = 32
SLOT = 16
HANDLER_SPAN = 0x100


def load_handlers():
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "gta6_native_handlers_01.002.001.csv")
    rows = []
    with open(path, newline="") as f:
        r = csv.reader(f)
        next(r)
        for row in r:
            rows.append((int(row[0], 16), row[1], row[2] if len(row) > 2 else ""))
    rows.sort()
    return [r[0] for r in rows], rows


def find_game(c):
    best = None
    for p in c.procs():
        try:
            if struct.unpack("<Q", c.read(p.pid, CTRL_TABLE_PTR, 8))[0]:
                return p.pid
        except Exception:
            pass
        if best is None and ("eboot" in p.name.lower() or p.name.upper().startswith("PPSA")):
            best = p.pid
    return best


class Tracer:
    def __init__(self, c, pid):
        self.c, self.pid = c, pid
        ptr = struct.unpack("<Q", c.read(pid, CTRL_TABLE_PTR, 8))[0]
        if not ptr:
            sys.exit("menu not loaded or built without the native logger (CTRL+0x810 is empty).")
        self.base = ptr
        head = c.read(pid, ptr, HDR)
        magic, on, ver, slots, _, total = struct.unpack("<QIIIIQ", head)
        if magic != MAGIC:
            sys.exit("table magic mismatch (0x%x) - wrong address or an old menu build" % magic)
        self.slots = slots
        self.addrs, self.rows = load_handlers()

    def on(self, v):
        self.c.write(self.pid, self.base + 8, struct.pack("<I", v))

    def clear(self):
        self.c.write(self.pid, self.base + HDR, b"\0" * (self.slots * SLOT))
        self.c.write(self.pid, self.base + 24, b"\0" * 8)

    def total(self):
        return struct.unpack("<Q", self.c.read(self.pid, self.base + 24, 8))[0]

    def read(self):
        raw = self.c.read(self.pid, self.base, HDR + self.slots * SLOT)
        on, total = struct.unpack_from("<I", raw, 8)[0], struct.unpack_from("<Q", raw, 24)[0]
        out = {}
        for i in range(self.slots):
            key, count, last = struct.unpack_from("<QII", raw, HDR + i * SLOT)
            if key:
                out[key] = (count, last)
        return on, total, out

    def resolve(self, ret):
        k = bisect.bisect_right(self.addrs, ret) - 1
        if k >= 0 and ret - self.addrs[k] < HANDLER_SPAN:
            a, h, n = self.rows[k]
            return a, h, n
        return None, None, None


def label(t, ret):
    a, h, n = t.resolve(ret)
    if a is None:
        return "ret 0x%x (no handler)" % ret
    return "%s %s%s" % (h, ("(%s) " % n) if n and not n.startswith("UNKNOWN") else "", "@0x%x" % a)


def cmd_watch(t, args):
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    outdir = args.out
    os.makedirs(outdir, exist_ok=True)
    log_path = os.path.join(outdir, "trace_%s.jsonl" % stamp)
    sum_path = os.path.join(outdir, "summary_%s.txt" % stamp)
    log = open(log_path, "w")
    markers = []
    lock = threading.Lock()

    def reader():
        for line in sys.stdin:
            with lock:
                markers.append((time.time(), line.strip() or "mark"))
            print("  >> marker: %s" % (line.strip() or "mark"))

    threading.Thread(target=reader, daemon=True).start()

    if args.clear:
        t.clear()
    t.on(1)
    print("native logger on. Idle baseline for %d s - do nothing in the game..." % args.baseline)
    prev = {}
    baseline = set()
    t0 = time.time()
    while time.time() - t0 < args.baseline:
        time.sleep(args.interval)
        _, _, cur = t.read()
        baseline.update(cur.keys())
    print("baseline: %d natives are called while idle. Now do things in the game; type a label + Enter to mark." % len(baseline))
    first_seen = {}
    prev = {k: v[0] for k, v in cur.items()}
    last_total = t.total()
    seg_index = 0
    seen_new = {}
    try:
        while True:
            time.sleep(args.interval)
            now = time.time()
            tot = t.total()
            if tot == last_total:
                continue
            last_total = tot
            on, total, cur = t.read()
            with lock:
                while seg_index < len(markers) and markers[seg_index][0] <= now:
                    log.write(json.dumps({"t": markers[seg_index][0], "marker": markers[seg_index][1]}) + "\n")
                    seg_index += 1
            for key, (count, last) in cur.items():
                d = count - prev.get(key, 0)
                if d <= 0:
                    continue
                a, h, n = t.resolve(key)
                ev = {"t": now, "ret": hex(key), "handler": hex(a) if a else None, "hash": h, "name": n,
                      "delta": d, "frame": last, "baseline": key in baseline}
                log.write(json.dumps(ev) + "\n")
                if key not in baseline and key not in first_seen:
                    first_seen[key] = now
                    seen_new[key] = d
                    print("  NEW %s x%d" % (label(t, key), d))
                elif key not in baseline:
                    seen_new[key] = seen_new.get(key, 0) + d
            prev = {k: v[0] for k, v in cur.items()}
            log.flush()
    except KeyboardInterrupt:
        pass
    finally:
        t.on(0)
        log.close()
        with lock:
            mk = list(markers)
        lines = ["Katze trace %s" % stamp, "baseline natives: %d" % len(baseline), ""]
        order = sorted(first_seen.items(), key=lambda kv: kv[1])
        bounds = [(m[0], m[1]) for m in mk]
        for ts, name in [(0, "(before first marker)")] + bounds:
            nxt = [b[0] for b in bounds if b[0] > ts]
            end = nxt[0] if nxt else float("inf")
            seg = [(k, seen_new.get(k, 0)) for k, tm in order if ts <= tm < end]
            if not seg and ts == 0:
                continue
            lines.append("== %s ==" % name)
            for k, cnt in sorted(seg, key=lambda x: -x[1]):
                lines.append("  %-60s calls=%d" % (label(t, k), cnt))
            lines.append("")
        open(sum_path, "w").write("\n".join(lines))
        print("\nsaved: %s\n       %s" % (log_path, sum_path))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", required=True, help="PS5 IP address")
    ap.add_argument("--port", type=int, default=744)
    ap.add_argument("--pid", type=int, help="game process id (auto-detected when omitted)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    for n in ("status", "on", "off", "clear"):
        sub.add_parser(n)
    w = sub.add_parser("watch")
    w.add_argument("--baseline", type=int, default=6, help="idle seconds used to learn background natives")
    w.add_argument("--interval", type=float, default=0.5)
    w.add_argument("--out", default="katze_trace")
    w.add_argument("--clear", action="store_true", help="zero the table first (256 KB write; normally not needed)")
    args = ap.parse_args()
    try:
        c = PS5Debug(args.host, port=args.port)
    except TypeError:
        c = PS5Debug(args.host)
    c.connect()
    pid = args.pid or find_game(c)
    if not pid:
        sys.exit("game process not found; pass --pid (see: ps5dbg procs)")
    t = Tracer(c, pid)
    if args.cmd == "status":
        on, total, cur = t.read()
        print("pid %d  table 0x%x  on=%d  total=%d  distinct=%d" % (pid, t.base, on, total, len(cur)))
    elif args.cmd == "on":
        t.on(1); print("on")
    elif args.cmd == "off":
        t.on(0); print("off")
    elif args.cmd == "clear":
        t.clear(); print("cleared")
    else:
        cmd_watch(t, args)


if __name__ == "__main__":
    main()
