#!/usr/bin/env python3
"""Measure every object x material and bake the level trims into zikzik.c.

Runs scripts/test_objects.c --fit (natively, in the zikzik-native image),
reads its per-cell correction rows and multiplies them into LEVEL_TRIM.
The String row is not used by the engine (the waveguide levels itself) and is
left at 1. Run it after changing any object's modes, MAT_TAB, the auto-level
reference or the strike weighting, then check with test_objects:

    python scripts/bake_trims.py            # one measure + bake pass
    python scripts/bake_trims.py --passes 2 # repeat until it settles
"""
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = ROOT / "src" / "dsp" / "zikzik.c"
IMAGE = "zikzik-native"
ROW_RE = re.compile(r"^TRIMROW (\d) " + " ".join([r"([0-9.]+)"] * 6) + r"\s*$", re.M)
TABLE_RE = re.compile(r"(static const float LEVEL_TRIM\[N_MODELS\]\[N_MAT\] = \{\n)(.*?)(\n\};)", re.S)


def measure():
    cmd = ("gcc -O2 -ffast-math -o /tmp/to scripts/test_objects.c src/dsp/zikzik.c -lm "
           "&& /tmp/to --fit")
    out = subprocess.run(["docker", "run", "--rm", "-v", f"{ROOT}:/repo", "-w", "/repo",
                          IMAGE, "bash", "-c", cmd], capture_output=True, text=True)
    rows = {int(m.group(1)): [float(x) for x in m.groups()[1:]] for m in ROW_RE.finditer(out.stdout)}
    if len(rows) != 7:
        sys.exit(f"could not read the fit:\n{out.stdout[-2000:]}\n{out.stderr[-2000:]}")
    worst = re.search(r"worst cell: ([+-][0-9.]+) dB", out.stdout)
    return rows, (worst.group(1) if worst else "?")


def bake(rows):
    s = SRC.read_text(encoding="utf8")
    m = TABLE_RE.search(s)
    if not m:
        sys.exit("LEVEL_TRIM table not found in zikzik.c")
    lines = m.group(2).split("\n")
    out = []
    o = 0
    for line in lines:
        nums = re.findall(r"([0-9.]+)f", line)
        if len(nums) == 6:
            cur = [float(x) for x in nums]
            new = [c * f for c, f in zip(cur, rows.get(o, [1.0] * 6))] if o > 0 else cur
            name = re.search(r"/\*\s*(\w+)\s*\*/", line)
            tag = f"/* {name.group(1):<8} */ " if name else ""
            out.append("    " + tag + "{ " + ", ".join(f"{x:.4f}f" for x in new) + " },")
            o += 1
        else:
            out.append(line)
    SRC.write_text(s[:m.start(2)] + "\n".join(out) + s[m.end(2):], encoding="utf8")


def main():
    passes = int(sys.argv[sys.argv.index("--passes") + 1]) if "--passes" in sys.argv else 1
    for p in range(passes):
        rows, worst = measure()
        print(f"pass {p + 1}: worst cell before baking {worst} dB")
        bake(rows)
    _, worst = measure()
    print(f"after baking: worst cell {worst} dB")


if __name__ == "__main__":
    main()
