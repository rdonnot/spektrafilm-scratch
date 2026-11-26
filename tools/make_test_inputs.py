"""Writes the quality-gate / profiler test inputs as raw float32 RGBA files.

    python -I tools/make_test_inputs.py [--out build/test_inputs] [--photo PATH]

Files (rows top to bottom, little-endian float32 RGBA, alpha 1, linear Rec.2020):
    synthetic_1920x1080.rgba32f   gradients, colour ramps, fine detail, flat patches,
    synthetic_3840x2160.rgba32f   small very bright highlights (up to 20 linear)
    portrait_1920x1080.rgba32f    the spektrafilm test photo (linear ProPhoto -> linear
                                  Rec.2020, +2 EV, scaled to 1080 lines, padded with 0.18 grey)

Every value is rounded to half precision so the half (GL RGBA16F) and float paths see the
same pixels. Deterministic: re-running gives identical bytes (the gate checks a hash of each
input against the hash stored with its reference).
"""
import argparse
import hashlib
import os
import sys

import numpy as np

# The portrait ships with spektrafilm: img/test/portrait_leaves_32bit_linear_prophoto_rgb.tif.
DEFAULT_PHOTO = os.environ.get("SPEKTRAFILM_TEST_PHOTO", "portrait_leaves_32bit_linear_prophoto_rgb.tif")

# Linear ProPhoto (ROMM, D50) -> XYZ D50 -> Bradford D50->D65 -> linear Rec.2020.
PROPHOTO_TO_XYZ_D50 = np.array([[0.7976749, 0.1351917, 0.0313534],
                                [0.2880402, 0.7118741, 0.0000857],
                                [0.0000000, 0.0000000, 0.8252100]])
BRADFORD_D50_TO_D65 = np.array([[0.9555766, -0.0230393, 0.0631636],
                                [-0.0282895, 1.0099416, 0.0210077],
                                [0.0122982, -0.0204830, 1.3299098]])
XYZ_D65_TO_REC2020 = np.array([[1.7166512, -0.3556708, -0.2533663],
                               [-0.6666844, 1.6164812, 0.0157685],
                               [0.0176399, -0.0427706, 0.9421031]])


def hsv_to_rgb(h, s, v):
    h6 = (h % 1.0) * 6.0
    c = v * s
    x = c * (1.0 - np.abs(h6 % 2.0 - 1.0))
    z = np.zeros_like(h6)
    sector = np.floor(h6).astype(int) % 6
    r = np.choose(sector, [c, x, z, z, x, c])
    g = np.choose(sector, [x, c, c, x, z, z])
    b = np.choose(sector, [z, z, x, c, c, x])
    m = v - c
    return np.stack([r + m, g + m, b + m], axis=-1)


def synthetic(width, height):
    """Resolution-independent layout; fine detail is in pixels."""
    img = np.full((height, width, 3), 0.05, dtype=np.float64)
    yy, xx = np.mgrid[0:height, 0:width].astype(np.float64)
    u = (xx + 0.5) / width
    v = (yy + 0.5) / height

    def band(v0, v1, u0=0.0, u1=1.0):
        return (v >= v0) & (v < v1) & (u >= u0) & (u < u1)

    # 1. Neutral linear gradient 0..1 and a log ramp 2^-10 .. 20 (exposure range + highlights).
    m = band(0.00, 0.08)
    img[m] = u[m][:, None]
    m = band(0.08, 0.16)
    ramp = np.exp2(-10.0 + (np.log2(20.0) + 10.0) * u)
    img[m] = ramp[m][:, None]

    # 2. Colour ramps: hue sweep at three exposures, and pure R/G/B/C/M/Y intensity ramps.
    for i, value in enumerate((0.18, 0.7, 3.0)):
        m = band(0.16 + i * 0.04, 0.20 + i * 0.04)
        img[m] = hsv_to_rgb(u[m], np.full(m.sum(), 0.9), np.full(m.sum(), value))
    primaries = [(1, 0, 0), (0, 1, 0), (0, 0, 1), (0, 1, 1), (1, 0, 1), (1, 1, 0)]
    for i, p in enumerate(primaries):
        m = band(0.28 + i * 0.02, 0.30 + i * 0.02)
        img[m] = (np.exp2(-8.0 + 11.0 * u[m]))[:, None] * np.array(p, dtype=np.float64)

    # 3. Fine detail (left): zone plate, 1/2/4 px line pairs and checkers.
    m = band(0.42, 0.70, 0.02, 0.30)
    cx, cy = 0.16 * width, 0.56 * height
    r2 = (xx - cx) ** 2 + (yy - cy) ** 2
    zone = 0.5 + 0.5 * np.cos(np.pi * r2 / (0.6 * height))
    img[m] = (0.02 + 0.6 * zone[m])[:, None]
    for i, period in enumerate((1, 2, 4)):
        m = band(0.42, 0.70, 0.32 + i * 0.06, 0.37 + i * 0.06)
        lines = ((xx // period) % 2 == 0)
        img[m] = np.where(lines[m], 0.8, 0.03)[:, None]
        m = band(0.42, 0.70, 0.50 + i * 0.04, 0.53 + i * 0.04) if i < 2 else band(0.42, 0.70, 0.58, 0.61)
        checker = (((xx // period) + (yy // period)) % 2 == 0)
        img[m] = np.where(checker[m], 0.5, 0.05)[:, None] * np.array([1.0, 0.9, 0.7])

    # 4. Flat patches (grain statistics): 0.02, 0.18, 0.5, 1.0 neutral, and a skin-ish tone.
    for i, value in enumerate((0.02, 0.18, 0.5, 1.0)):
        m = band(0.42, 0.56, 0.63 + i * 0.09, 0.71 + i * 0.09)
        img[m] = value
    m = band(0.56, 0.70, 0.63, 0.98)
    img[m] = np.array([0.42, 0.26, 0.18])

    # 5. Dark field with small very bright highlights (halation / diffusion / glare).
    m = band(0.72, 1.00)
    img[m] = 0.01
    colors = [(1.0, 1.0, 1.0), (1.0, 0.75, 0.45), (0.5, 0.7, 1.0), (1.0, 0.3, 0.2)]
    peaks = (2.0, 5.0, 10.0, 20.0)
    radii = (1.0, 2.0, 3.5, 6.0)
    for i, peak in enumerate(peaks):
        for j, radius in enumerate(radii):
            px = (0.06 + 0.12 * j + 0.5 * (i % 2)) * width
            py = (0.78 + 0.11 * (i // 2)) * height
            d2 = (xx - px) ** 2 + (yy - py) ** 2
            spot = d2 <= radius * radius
            img[spot] = peak * np.array(colors[(i + j) % len(colors)])
    # A thin bright line and a bright disc next to a dark edge.
    m = band(0.975, 0.98, 0.05, 0.95)
    img[m] = 8.0
    d2 = (xx - 0.93 * width) ** 2 + (yy - 0.86 * height) ** 2
    img[d2 <= (0.02 * height) ** 2] = np.array([12.0, 11.0, 9.0])
    return img


def portrait(path, width, height):
    import cv2
    bgr = cv2.imread(path, cv2.IMREAD_UNCHANGED)
    if bgr is None:
        sys.exit("cannot read " + path)
    rgb = bgr[:, :, :3][:, :, ::-1].astype(np.float64)
    matrix = XYZ_D65_TO_REC2020 @ BRADFORD_D50_TO_D65 @ PROPHOTO_TO_XYZ_D50
    rgb = np.einsum("ij,hwj->hwi", matrix, rgb) * 4.0  # +2 EV: the scan is dark (mean 0.026)
    scale = height / rgb.shape[0]
    new_w = min(width, int(round(rgb.shape[1] * scale)))
    resized = cv2.resize(rgb.astype(np.float32), (new_w, height), interpolation=cv2.INTER_CUBIC).astype(np.float64)
    img = np.full((height, width, 3), 0.18, dtype=np.float64)
    x0 = (width - new_w) // 2
    img[:, x0:x0 + new_w] = resized
    return np.maximum(img, 0.0)


def write(path, rgb):
    h, w, _ = rgb.shape
    rgba = np.ones((h, w, 4), dtype=np.float32)
    rgba[:, :, :3] = rgb.astype(np.float16).astype(np.float32)  # half-exact values
    data = rgba.astype("<f4").tobytes()
    with open(path, "wb") as f:
        f.write(data)
    print("%-28s %dx%d  min %.4g  mean %.4g  max %.4g  sha256 %s" % (
        os.path.basename(path), w, h, rgba[:, :, :3].min(), rgba[:, :, :3].mean(), rgba[:, :, :3].max(),
        hashlib.sha256(data).hexdigest()[:16]))


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", default=os.path.join(here, "..", "build", "test_inputs"))
    parser.add_argument("--photo", default=DEFAULT_PHOTO)
    args = parser.parse_args()
    os.makedirs(args.out, exist_ok=True)
    for w, h in ((1920, 1080), (3840, 2160)):
        write(os.path.join(args.out, "synthetic_%dx%d.rgba32f" % (w, h)), synthetic(w, h))
    write(os.path.join(args.out, "portrait_1920x1080.rgba32f"), portrait(args.photo, 1920, 1080))


if __name__ == "__main__":
    main()
