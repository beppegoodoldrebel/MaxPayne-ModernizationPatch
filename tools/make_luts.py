"""Write sample .cube colour tables (3D LUTs) for the DX11 driver's effects (photo mode panel, LUT).
All are formulas written here (no third-party tables): 4 first ones, 10 more (2026-12-04).

Usage: python tools/make_luts.py <output dir>   (e.g. "<game>\\e2driver\\luts")
Each table is 17^3, red fastest (the .cube order effects.h reads).
"""
import os
import sys

N = 17


def clamp(v):
    return 0.0 if v < 0 else 1.0 if v > 1 else v


def luma(r, g, b):
    return 0.299 * r + 0.587 * g + 0.114 * b


def sepia(r, g, b):
    return (clamp(r * 0.393 + g * 0.769 + b * 0.189), clamp(r * 0.349 + g * 0.686 + b * 0.168),
            clamp(r * 0.272 + g * 0.534 + b * 0.131))


def teal_orange(r, g, b):
    # shadows towards teal, highlights towards orange, a little extra contrast
    l = luma(r, g, b)
    s = (l - 0.5) * 2  # -1 shadows .. 1 highlights
    r2, g2, b2 = r + 0.08 * s, g + 0.02 * s * (1 if s > 0 else -0.5), b - 0.10 * s
    return tuple(clamp((c - 0.5) * 1.1 + 0.5) for c in (r2, g2, b2))


def noir_blue(r, g, b):
    # cold, desaturated night (the game's New York winter)
    l = luma(r, g, b)
    r2, g2, b2 = (l * 0.7 + r * 0.3), (l * 0.7 + g * 0.3), (l * 0.7 + b * 0.3)
    return clamp(r2 * 0.92), clamp(g2 * 0.98), clamp(b2 * 1.12 + 0.02)


def bleach_bypass(r, g, b):
    l = luma(r, g, b)
    out = []
    for c in (r, g, b):
        blend = 2 * c * l if l < 0.5 else 1 - 2 * (1 - c) * (1 - l)
        out.append(clamp(c * 0.4 + blend * 0.6))
    gray = luma(*out)
    return tuple(clamp(gray * 0.5 + c * 0.5) for c in out)


# ---- ten more (user, 2026-12-04) ----

def sat(r, g, b, s):
    l = luma(r, g, b)
    return l + (r - l) * s, l + (g - l) * s, l + (b - l) * s


def contrast(c, k, pivot=0.5):
    return (c - pivot) * k + pivot


def smooth(x):  # S-curve on 0..1
    x = clamp(x)
    return x * x * (3 - 2 * x)


def graphic_novel(r, g, b):
    # the game's comic panels: almost black and white, hard contrast, deep blacks, a trace of warm paper
    # (the game's scenes are dark: lifted first, contrast around a low pivot, else everything went black)
    r, g, b = sat(r, g, b, 0.15)
    out = [smooth(contrast(clamp(c) ** 0.7, 1.35, 0.32)) for c in (r, g, b)]
    return clamp(out[0] * 1.02 + 0.01), clamp(out[1] * 1.0), clamp(out[2] * 0.95)


def max_payne_2(r, g, b):
    # cold blue-green, desaturated; shadows cold, highlights a muted warm
    r, g, b = sat(r, g, b, 0.6)
    s = (luma(r, g, b) - 0.5) * 2
    r2 = r - 0.04 + 0.03 * max(s, 0)
    g2 = g + 0.02
    b2 = b + 0.06 - 0.04 * max(s, 0)
    return tuple(clamp(contrast(c, 1.08)) for c in (r2, g2, b2))


def sao_paulo(r, g, b):
    # hot, dirty yellow-orange, strong contrast, crushed blacks
    r, g, b = sat(r, g, b, 1.1)
    r2, g2, b2 = r * 1.08 + 0.03, g * 1.0 + 0.02, b * 0.72
    return tuple(clamp(contrast(c, 1.2, 0.45)) for c in (r2, g2, b2))


def winter_night(r, g, b):
    # deep blue night, snowy streets: highlights stay near white, shadows go navy
    r, g, b = sat(r, g, b, 0.5)
    l = luma(r, g, b)
    shadow = 1 - l
    return clamp(r * 0.85 - 0.02 * shadow), clamp(g * 0.92 + 0.01 * shadow), clamp(b * 1.08 + 0.10 * shadow)


def film_warm(r, g, b):
    # 1970s film stock: warm, softer contrast, lifted blacks, slightly faded
    r, g, b = sat(r, g, b, 0.85)
    r2, g2, b2 = r * 1.04 + 0.02, g * 1.0 + 0.01, b * 0.88
    return tuple(clamp(0.06 + c * 0.9) for c in (r2, g2, b2))


def cross_process(r, g, b):
    # cross-processed film: yellow-green highlights, blue shadows, punchy
    r2 = smooth(contrast(r, 1.15, 0.5))
    g2 = clamp(g * 1.05 + 0.03)
    b2 = clamp(b * 0.7 + 0.12)
    return clamp(r2), g2, b2


def night_vision(r, g, b):
    # green monochrome image intensifier
    l = smooth(clamp(luma(r, g, b) * 1.25))
    return clamp(l * 0.25), clamp(0.04 + l * 0.96), clamp(l * 0.2)


def vhs(r, g, b):
    # washed-out tape: grey blacks, soft whites, colours bleeding towards magenta / cyan
    r, g, b = sat(r, g, b, 0.75)
    r2, g2, b2 = r * 1.03 + 0.02, g * 0.96, b * 1.02 + 0.03
    return tuple(clamp(0.08 + c * 0.82) for c in (r2, g2, b2))


def matrix(r, g, b):
    # green cast, strong contrast, reds pulled down
    r, g, b = sat(r, g, b, 0.55)
    r2, g2, b2 = r * 0.82, g * 1.08 + 0.03, b * 0.85
    return tuple(clamp(smooth(contrast(c, 1.15))) for c in (r2, g2, b2))


def sunset(r, g, b):
    # warm orange-pink over everything, gentle contrast
    l = luma(r, g, b)
    r2 = r * 1.06 + 0.05
    g2 = g * 0.96 + 0.02 * l
    b2 = b * 0.85 + 0.04 * (1 - l)
    return tuple(clamp(contrast(c, 1.05)) for c in (r2, g2, b2))


TABLES = {"sepia.cube": sepia, "teal_orange.cube": teal_orange, "noir_blue.cube": noir_blue,
          "bleach_bypass.cube": bleach_bypass,
          "graphic_novel.cube": graphic_novel, "max_payne_2.cube": max_payne_2, "sao_paulo.cube": sao_paulo,
          "winter_night.cube": winter_night, "film_warm.cube": film_warm, "cross_process.cube": cross_process,
          "night_vision.cube": night_vision, "vhs.cube": vhs, "matrix.cube": matrix, "sunset.cube": sunset}


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "."
    os.makedirs(out, exist_ok=True)
    for name, fn in TABLES.items():
        with open(os.path.join(out, name), "w", newline="\n") as f:
            f.write(f"TITLE \"{name[:-5]}\"\nLUT_3D_SIZE {N}\n")
            for bi in range(N):
                for gi in range(N):
                    for ri in range(N):
                        r, g, b = fn(ri / (N - 1), gi / (N - 1), bi / (N - 1))
                        f.write(f"{r:.6f} {g:.6f} {b:.6f}\n")
        print("wrote", os.path.join(out, name))


if __name__ == "__main__":
    main()
