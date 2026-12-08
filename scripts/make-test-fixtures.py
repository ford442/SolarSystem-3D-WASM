#!/usr/bin/env python3
"""Write the committed stand-ins for the deploy-only core resources (tests/fixtures/web-assets/).

The page cannot start without phobos/deimos/saturn_ring/uranus_ring.obj, Star_Spectrum_Low.dds and
flares_bright_Low.dds (src/ResourceManifest.cpp), and it plays the music in web/src/music.ts. The real
files are published by `deploy.py assets`, never committed (sphere.obj, the one committed model, is
served from resource/models/ by the preview itself). The browser smoke suite serves these stand-ins
from the preview server when the build has no copy (web/vite.config.ts, SOLARSYSTEM_TEST_FIXTURES), so
CI never depends on a deployed file. They never enter dist/ or resource/, so nothing here can be
uploaded over a real asset.

Output is deterministic: rerun this and `git diff --exit-code tests/fixtures` must stay clean.
  python3 scripts/make-test-fixtures.py
"""
import math
import os
import struct

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tests", "fixtures", "web-assets", "resource")


def write(path: str, data: bytes) -> None:
    full = os.path.join(ROOT, path)
    os.makedirs(os.path.dirname(full), exist_ok=True)
    with open(full, "wb") as out:
        out.write(data)
    print(f"wrote {path} ({len(data)} B)")


def obj_ellipsoid(name: str, radii, sectors: int = 16, stacks: int = 8) -> bytes:
    """A low-poly UV ellipsoid with positions, UVs and normals (what Assimp + CalcTangentSpace need)."""
    lines = [f"# {name}: test stand-in ellipsoid, radii {radii}", f"o {name}"]
    vs, vts, vns = [], [], []
    for i in range(stacks + 1):
        phi = math.pi / 2 - i * math.pi / stacks
        for j in range(sectors + 1):
            theta = j * 2 * math.pi / sectors
            n = (math.cos(phi) * math.cos(theta), math.cos(phi) * math.sin(theta), math.sin(phi))
            vs.append(tuple(n[k] * radii[k] for k in range(3)))
            vns.append(n)
            vts.append((j / sectors, i / stacks))
    lines += [f"v {x:.6f} {y:.6f} {z:.6f}" for x, y, z in vs]
    lines += [f"vt {u:.6f} {v:.6f}" for u, v in vts]
    lines += [f"vn {x:.6f} {y:.6f} {z:.6f}" for x, y, z in vns]
    for i in range(stacks):
        for j in range(sectors):
            a = i * (sectors + 1) + j + 1
            b = a + sectors + 1
            if i != 0:
                lines.append(f"f {a}/{a}/{a} {b}/{b}/{b} {a + 1}/{a + 1}/{a + 1}")
            if i != stacks - 1:
                lines.append(f"f {a + 1}/{a + 1}/{a + 1} {b}/{b}/{b} {b + 1}/{b + 1}/{b + 1}")
    return ("\n".join(lines) + "\n").encode()


def obj_ring(name: str, inner: float, outer: float, segments: int = 64) -> bytes:
    """A flat annulus in the XZ plane (normal +Y); u runs across the ring, v around it."""
    lines = [f"# {name}: test stand-in ring, radii {inner}..{outer}", f"o {name}", "vn 0.000000 1.000000 0.000000"]
    vs, vts = [], []
    for j in range(segments + 1):
        theta = j * 2 * math.pi / segments
        for r, u in ((inner, 0.0), (outer, 1.0)):
            vs.append((r * math.cos(theta), 0.0, r * math.sin(theta)))
            vts.append((u, j / segments))
    lines += [f"v {x:.6f} {y:.6f} {z:.6f}" for x, y, z in vs]
    lines += [f"vt {u:.6f} {v:.6f}" for u, v in vts]
    for j in range(segments):
        a = 2 * j + 1  # inner at j, outer at j (a+1), inner at j+1 (a+2), outer at j+1 (a+3)
        # Counter-clockwise seen from +Y, to face the +Y normal (the ring pass culls back faces).
        lines.append(f"f {a}/{a}/1 {a + 2}/{a + 2}/1 {a + 1}/{a + 1}/1")
        lines.append(f"f {a + 2}/{a + 2}/1 {a + 3}/{a + 3}/1 {a + 1}/{a + 1}/1")
    return ("\n".join(lines) + "\n").encode()


def dds_4x4(rgba) -> bytes:
    """Same header as scripts/make_placeholder_dds.py: 4x4 uncompressed A8R8G8B8."""
    r, g, b, a = rgba
    header = struct.pack(
        "<4s7I44s2I4s5I5I", b"DDS ", 124, 0x0000100F, 4, 4, 16, 1, 1, b"\0" * 44,
        32, 0x41, b"\0" * 4, 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000, 0x1000, 0, 0, 0, 0,
    )
    assert len(header) == 128
    return header + bytes((b, g, r, a)) * 16


def mp3_silence(frames: int = 40) -> bytes:
    """About one second of silence: MPEG-1 Layer III, 128 kbps, 44.1 kHz, stereo, 417-byte frames of zeros."""
    header = bytes((0xFF, 0xFB, 0x90, 0x00))
    return (header + bytes(417 - len(header))) * frames


# web/src/music.ts's playlist: the page skips a track that fails to load, and the strict collector fails on that.
MUSIC_TRACKS = (
    "Stellardrone - Galaxies",
    "Stellardrone - Mars",
    "Stellardrone - Billions And Billions",
    "Stellardrone - Gravitation (Remix)",
    "Stellardrone - The Edge of Forever",
)


def main() -> int:
    write("models/phobos.obj", obj_ellipsoid("phobos", (1.0, 0.85, 0.75)))
    write("models/deimos.obj", obj_ellipsoid("deimos", (1.0, 0.8, 0.7)))
    write("models/saturn_ring.obj", obj_ring("saturn_ring", 22.0, 43.7))   # SystemVisuals.h kRings
    write("models/uranus_ring.obj", obj_ring("uranus_ring", 12.6, 16.0))
    write("textures_low/Star_Spectrum_Low.dds", dds_4x4((255, 230, 180, 255)))
    write("textures_low/flares_bright_Low.dds", dds_4x4((255, 255, 255, 255)))
    for track in MUSIC_TRACKS:
        write(f"sounds/{track}.mp3", mp3_silence())
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
