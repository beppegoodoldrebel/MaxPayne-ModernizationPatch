"""Summarise out/trace/driver_trace.json: hits per driver method, grouped by the calling module.

Usage: python tools/trace_report.py out/trace/driver_trace.json [--values LABEL_SUBSTRING]
"""
import json
import sys
from collections import Counter


def main():
    t = json.load(open(sys.argv[1], encoding="utf-8"))
    want_values = sys.argv[sys.argv.index("--values") + 1] if "--values" in sys.argv else None
    print(f"trace: {t['seconds']} s, driver at {t['driver_base']}")
    hit = never = 0
    outside = []
    for key, m in t["methods"].items():
        label = " | ".join(m["labels"])
        if not m["hits"]:
            never += 1
            continue
        hit += 1
        mods = Counter()
        for c, n in m.get("callers", {}).items():
            mods[c.split("+")[0]] += n
        ext = {k: v for k, v in mods.items() if k != "e2_d3d8_driver_mfc.dll"}
        if ext:
            outside.append((label, m["hits"], dict(mods)))
        if want_values and want_values in label:
            print(f"\n== values of {label} ({m.get('distinct_values')} distinct)")
            for v, n in m.get("values", {}).items():
                print(f"  {v:28s} x{n}")
    print(f"methods hit: {hit}, never hit: {never}")
    print("\n== methods called from outside the driver (module -> calls, capped)")
    for label, hits, mods in sorted(outside):
        print(f"  {hits:6d}  {label:70s} {mods}")


if __name__ == "__main__":
    main()
