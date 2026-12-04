"""Summarise the jumps in a movelog.csv (driver [Debug] MoveLog=1, src/e2_d3d11_driver/movelog.h).

Usage: python tools/movelog_jumps.py <movelog.csv> [--steps N]
A jump = the ground-snap lockout going up to ~0.5 s. For each: steps until Max is airborne, horizontal speed carried
into the flight, flight time and horizontal distance until he lands (airborne flag cleared).
"""
import csv
import math
import sys


def main():
    path = sys.argv[1]
    show = int(sys.argv[sys.argv.index("--steps") + 1]) if "--steps" in sys.argv else 0
    rows = list(csv.DictReader(open(path)))
    for r in rows:
        for k, v in r.items():
            r[k] = float(v)
    print("%d steps, frames %d..%d" % (len(rows), rows[0]["frame"], rows[-1]["frame"]))
    dts = sorted(r["realdt"] for r in rows if r["realdt"] > 0)
    if dts:
        print("real dt median %.4f s (%.0f fps)" % (dts[len(dts) // 2], 1 / dts[len(dts) // 2]))
    n = 0
    for i in range(1, len(rows)):
        if not (rows[i]["snaplock"] > 0.45 and rows[i - 1]["snaplock"] < 0.4):
            continue
        n += 1
        j = i
        while j < len(rows) and not rows[j]["air"]:
            j += 1
        if j >= len(rows):
            break
        k = j
        while k < len(rows) and rows[k]["air"]:
            k += 1
        a, b = rows[i], rows[min(k, len(rows) - 1)]
        vh = math.hypot(rows[j]["carried_vx"], rows[j]["carried_vz"])
        dist = math.hypot(b["x"] - a["x"], b["z"] - a["z"])
        t = sum(r["dt"] for r in rows[i:k])
        print("jump %d at frame %d: scale %.2f, %d steps (%.4f s game) on the ground, carried speed %.2f m/s, "
              "airborne %d steps %.3f s game, rise %.3f m, distance %.2f m"
              % (n, a["frame"], a["scale"], j - i, sum(r["dt"] for r in rows[i:j]), vh, k - j, t,
                 max(r["y"] for r in rows[i:k + 1]) - a["y"], dist))
        for r in rows[i - 2:i + show]:
            print("   f%d dt %.5f free %d->%d air %d->%d dy %+.4f carried %.2f %.2f %.2f fall %.2f %.2f %.2f anim %.4f %.4f %.4f"
                  % (r["frame"], r["dt"], r["free_before"], r["free"], r["air_before"], r["air"], r["dy"],
                     r["carried_vx"], r["carried_vy"], r["carried_vz"], r["fall_vx"], r["fall_vy"], r["fall_vz"],
                     r["anim_dx"], r["anim_dy"], r["anim_dz"]))


if __name__ == "__main__":
    main()
