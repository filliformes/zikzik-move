#!/usr/bin/env python3
"""Write src/module.json's ui_hierarchy + chain_params from the DSP itself.

The C parameter table (PDESC in src/dsp/zikzik.c) is the single source of
truth; the host reads ui_hierarchy from the DSP, and module.json must mirror
it. Run after any parameter/page change:

    python scripts/sync_module_json.py          # rewrite module.json
    python scripts/sync_module_json.py --check  # exit 1 if it is out of date
"""
import json
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
MODULE_JSON = ROOT / "src" / "module.json"
SPLIT = "@@SPLIT@@"


IMAGE = "zikzik-native"


def native(cmd):
    """Run a shell command in the native-gcc image with the repo at /repo."""
    if subprocess.run(["docker", "image", "inspect", IMAGE], capture_output=True).returncode != 0:
        subprocess.run(["docker", "build", "-q", "-t", IMAGE, "-f",
                        str(ROOT / "scripts" / "Dockerfile.native"), str(ROOT / "scripts")],
                       check=True, capture_output=True)
    return subprocess.run(["docker", "run", "--rm", "-v", f"{ROOT}:/repo", "-w", "/repo",
                           IMAGE, "bash", "-c", cmd], capture_output=True, text=True)


def served():
    out = native("gcc -O2 -ffast-math -o /tmp/du scripts/dump_param.c src/dsp/zikzik.c -lm && "
                 f"/tmp/du ui_hierarchy && echo && echo {SPLIT} && /tmp/du chain_params")
    if out.returncode != 0:
        sys.exit(f"dump failed:\n{out.stderr}")
    ui, cp = out.stdout.split(SPLIT)
    return json.loads(ui), json.loads(cp)


def main():
    ui, cp = served()
    mod = json.loads(MODULE_JSON.read_text(encoding="utf8"))
    caps = mod.setdefault("capabilities", {})
    if "--check" in sys.argv:
        if caps.get("ui_hierarchy") != ui or caps.get("chain_params") != cp:
            sys.exit("module.json is out of date: run python scripts/sync_module_json.py")
        print(f"module.json matches the DSP ({len(cp)} params, {len(ui['levels'])} pages)")
        return
    caps["ui_hierarchy"] = ui
    caps["chain_params"] = cp
    MODULE_JSON.write_text(json.dumps(mod, indent=2, ensure_ascii=False) + "\n", encoding="utf8")
    print(f"wrote {MODULE_JSON.relative_to(ROOT)}: {len(cp)} params, {len(ui['levels'])} pages")


if __name__ == "__main__":
    main()
