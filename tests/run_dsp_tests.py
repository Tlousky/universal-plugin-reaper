#!/usr/bin/env python3
"""Cross-platform DSP test runner mirroring upstream tests/run.sh."""

from __future__ import annotations
import glob
import json
import os
import re
import shlex
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def find_uprender() -> Path:
    candidates = [
        ROOT / "build" / "uprender.exe",
        ROOT / "build" / "uprender",
        ROOT / "build" / "Release" / "uprender.exe",
        ROOT / "build" / "Debug" / "uprender.exe",
    ]
    for c in candidates:
        if c.exists():
            return c
    raise SystemExit("uprender binary not found under build/")


def run_case(uprender: Path, patch: Path, args_str: str, want_exit: int) -> tuple[bool, str]:
    cmd = [str(uprender), str(patch)] + shlex.split(args_str)
    proc = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    ok = proc.returncode == want_exit
    out = (proc.stdout + proc.stderr).strip()
    return ok, f"exit {proc.returncode}, wanted {want_exit}\n{out}"


def main() -> int:
    uprender = find_uprender()
    (ROOT / "tests" / "out" / "media").mkdir(parents=True, exist_ok=True)
    passed = 0
    failed = 0

    for p in sorted(glob.glob(str(ROOT / "tests" / "dsp" / "*.js"))):
        patch = Path(p)
        text = patch.read_text(encoding="utf-8")
        m_args = re.search(r"@uprender:\s*(.*)", text)
        m_exit = re.search(r"@expect-exit:\s*(\d+)", text)
        args_str = m_args.group(1).strip() if m_args else ""
        want = int(m_exit.group(1)) if m_exit else 0
        ok, detail = run_case(uprender, patch, args_str, want)
        rel = patch.relative_to(ROOT).as_posix()
        if ok:
            passed += 1
            print(f"PASS  {rel}")
        else:
            failed += 1
            print(f"FAIL  {rel}  ({detail})")

    for p in sorted(glob.glob(str(ROOT / "resources" / "default-library" / "examples" / "*.js"))):
        patch = Path(p)
        name = patch.name
        if name.startswith(("05-", "10-", "11-")):
            args_str = "--blocks 50"
        else:
            args_str = "--midi 0:903C64 --blocks 200 --expect-rms 0:0.01:1"
        ok, detail = run_case(uprender, patch, args_str, 0)
        rel = patch.relative_to(ROOT).as_posix()
        if ok:
            passed += 1
            print(f"PASS  {rel}")
        else:
            failed += 1
            print(f"FAIL  {rel}  ({detail})")

    starters = {
        "sound": "--library none --blocks 50 --expect-rms 0:0.05:1",
        "synth": "--library none --midi 0:903C64 --blocks 200 --expect-rms 0:0.01:1",
        "effect": "--library none --input sine --blocks 50 --expect-rms 0:0.1:1",
    }
    for kind, args_str in starters.items():
        patch = ROOT / "resources" / "empty-library" / f"new-{kind}.js"
        ok, detail = run_case(uprender, patch, args_str, 0)
        rel = patch.relative_to(ROOT).as_posix()
        if ok:
            passed += 1
            print(f"PASS  {rel}")
        else:
            failed += 1
            print(f"FAIL  {rel}  ({detail})")

    catalog_path = ROOT / "resources" / "presets" / "catalog.json"
    if catalog_path.exists():
        catalog = json.loads(catalog_path.read_text(encoding="utf-8"))
        chord_midi = (
            "--midi 0:90306e --midi 0:90346e --midi 0:90376e "
            "--midi 0:903c6e --midi 0:90406e --midi 0:90436e"
        )
        for entry in catalog:
            patch = ROOT / "resources" / "presets" / entry["file"]
            if entry.get("type") == "effect":
                args_str = "--input sine:220:0.3 --sr 48000 --frames 256 --blocks 80 --expect-rms 0:0.05:0.95"
            else:
                args_str = f"{chord_midi} --sr 48000 --frames 256 --blocks 160 --expect-rms 0:0.005:0.95"
            ok, detail = run_case(uprender, patch, args_str, 0)
            if ok:
                m_ch = re.search(r"ch0\s+rms=(\S+)\s+peak=(\S+)", detail)
                if not m_ch:
                    ok = False
                    detail = f"missing ch0 rms/peak in output\n{detail}"
                else:
                    rms_s, peak_s = m_ch.group(1), m_ch.group(2)
                    try:
                        rms_v, peak_v = float(rms_s), float(peak_s)
                    except ValueError:
                        rms_v, peak_v = float("nan"), float("nan")
                    import math
                    if not (math.isfinite(rms_v) and math.isfinite(peak_v)):
                        ok = False
                        detail = f"non-finite audio output rms={rms_s} peak={peak_s}"
                    elif peak_v > 0.999:
                        ok = False
                        detail = f"clipping peak={peak_v:.6f} > 0.999"
            rel = patch.relative_to(ROOT).as_posix()
            if ok:
                passed += 1
                print(f"PASS  {rel}")
            else:
                failed += 1
                print(f"FAIL  {rel}  ({detail})")

    print(f"==> uprender: {passed} passed, {failed} failed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
