#!/usr/bin/env python3
"""
Generate PROGMEM Low-Poly 3D satellite models header: src/core/sat_models_data.h
Supports multi-part boxes, double-sided solar panels, and multi-segment trusses
with per-face material colors and flags.
"""

import os
import math

FLAG_DOUBLE_SIDED = 0x01
FLAG_SPECULAR     = 0x02

class MeshBuilder:
    def __init__(self, name):
        self.name = name
        self.verts = []
        self.faces = []

    def add_vert(self, x, y, z):
        idx = len(self.verts)
        self.verts.append((float(x), float(y), float(z)))
        return idx

    def add_tri(self, i0, i1, i2, rgb, flags=0):
        self.faces.append((i0, i1, i2, rgb[0], rgb[1], rgb[2], flags))

    def add_quad(self, i0, i1, i2, i3, rgb, flags=0):
        self.add_tri(i0, i1, i2, rgb, flags)
        self.add_tri(i0, i2, i3, rgb, flags)

    def add_box(self, cx, cy, cz, sx, sy, sz, rgb, flags=0):
        hx, hy, hz = sx * 0.5, sy * 0.5, sz * 0.5
        # 8 corners
        v0 = self.add_vert(cx - hx, cy - hy, cz - hz)
        v1 = self.add_vert(cx + hx, cy - hy, cz - hz)
        v2 = self.add_vert(cx + hx, cy + hy, cz - hz)
        v3 = self.add_vert(cx - hx, cy + hy, cz - hz)
        v4 = self.add_vert(cx - hx, cy - hy, cz + hz)
        v5 = self.add_vert(cx + hx, cy - hy, cz + hz)
        v6 = self.add_vert(cx + hx, cy + hy, cz + hz)
        v7 = self.add_vert(cx - hx, cy + hy, cz + hz)
        # CCW outward faces
        self.add_quad(v4, v5, v6, v7, rgb, flags) # +Z
        self.add_quad(v1, v0, v3, v2, rgb, flags) # -Z
        self.add_quad(v3, v7, v6, v2, rgb, flags) # +Y
        self.add_quad(v0, v1, v5, v4, rgb, flags) # -Y
        self.add_quad(v1, v2, v6, v5, rgb, flags) # +X
        self.add_quad(v0, v4, v7, v3, rgb, flags) # -X

    def add_panel_xz(self, cx, cy, cz, sx, sz, rgb, flags=(FLAG_DOUBLE_SIDED | FLAG_SPECULAR)):
        hx, hz = sx * 0.5, sz * 0.5
        v0 = self.add_vert(cx - hx, cy, cz - hz)
        v1 = self.add_vert(cx + hx, cy, cz - hz)
        v2 = self.add_vert(cx + hx, cy, cz + hz)
        v3 = self.add_vert(cx - hx, cy, cz + hz)
        self.add_quad(v0, v1, v2, v3, rgb, flags)

    def add_split_solar_wing(self, cx, cy, cz, span_x, chord_z, gap_x, rgb_gold, rgb_frame):
        # Central mast/spine along Z
        self.add_box(cx, cy, cz, gap_x * 0.75, 0.015, chord_z, rgb_frame, 0)
        # Left & right blade strips (matching ISS dual-blanket SAW aesthetic)
        blade_w = (span_x - gap_x) * 0.5
        self.add_panel_xz(cx - (gap_x * 0.5 + blade_w * 0.5), cy, cz, blade_w, chord_z, rgb_gold)
        self.add_panel_xz(cx + (gap_x * 0.5 + blade_w * 0.5), cy, cz, blade_w, chord_z, rgb_gold)

    def add_cylinder_z(self, cx, cy, cz, radius, length, segs, rgb):
        hz = length * 0.5
        ring_front = []
        ring_back = []
        for i in range(segs):
            a = 2.0 * math.pi * i / segs
            px = cx + radius * math.cos(a)
            py = cy + radius * math.sin(a)
            ring_front.append(self.add_vert(px, py, cz + hz))
            ring_back.append(self.add_vert(px, py, cz - hz))
        c_front = self.add_vert(cx, cy, cz + hz)
        c_back = self.add_vert(cx, cy, cz - hz)
        for i in range(segs):
            ni = (i + 1) % segs
            self.add_quad(ring_back[i], ring_back[ni], ring_front[ni], ring_front[i], rgb)
            self.add_tri(c_front, ring_front[i], ring_front[ni], rgb)
            self.add_tri(c_back, ring_back[ni], ring_back[i], rgb)

    def add_cylinder_x(self, cx, cy, cz, radius, length, segs, rgb):
        hx = length * 0.5
        ring_p = []
        ring_n = []
        for i in range(segs):
            a = 2.0 * math.pi * i / segs
            py = cy + radius * math.cos(a)
            pz = cz + radius * math.sin(a)
            ring_p.append(self.add_vert(cx + hx, py, pz))
            ring_n.append(self.add_vert(cx - hx, py, pz))
        cp = self.add_vert(cx + hx, cy, cz)
        cn = self.add_vert(cx - hx, cy, cz)
        for i in range(segs):
            ni = (i + 1) % segs
            self.add_quad(ring_n[i], ring_p[i], ring_p[ni], ring_n[ni], rgb)
            self.add_tri(cp, ring_p[i], ring_p[ni], rgb)
            self.add_tri(cn, ring_n[ni], ring_n[i], rgb)


def build_iss():
    m = MeshBuilder("MODEL_ISS")
    WHITE      = (242, 245, 250)
    SILVER     = (190, 200, 215)
    DARK_TRUSS = (110, 120, 135)
    GOLD_SOLAR = (245, 165, 32)
    RAD_BLUE   = (70, 125, 245)
    DOCK_RING  = (230, 195, 70)

    # 1. Integrated Truss Structure along X (-0.84 to +0.84)
    m.add_box(0.0, 0.0, 0.0, 1.68, 0.045, 0.055, SILVER)
    m.add_box(0.0, 0.025, 0.0, 0.55, 0.035, 0.070, WHITE)

    # 2. 4 pairs (8 wings) of iconic dual-blanket golden Solar Array Wings
    for sx in (-0.75, -0.54, 0.54, 0.75):
        # +Z and -Z wings from the truss
        m.add_split_solar_wing(sx, 0.01,  0.34, 0.16, 0.58, 0.024, GOLD_SOLAR, DARK_TRUSS)
        m.add_split_solar_wing(sx, 0.01, -0.34, 0.16, 0.58, 0.024, GOLD_SOLAR, DARK_TRUSS)

    # 3. Thermal Control Radiators (blue-violet panels behind central truss)
    for rx in (-0.28, -0.17, 0.17, 0.28):
        m.add_panel_xz(rx, 0.015, -0.21, 0.08, 0.26, RAD_BLUE)

    # 4. Pressurized Habitation & Lab Modules along Z (Zvezda -> Zarya -> Unity -> Destiny -> Harmony)
    m.add_cylinder_z(0.0, -0.02, -0.05, 0.068, 0.62, 6, WHITE)
    m.add_cylinder_z(0.0, -0.02, -0.44, 0.055, 0.22, 6, SILVER) # Russian segment tail
    m.add_cylinder_z(0.0, -0.02,  0.30, 0.058, 0.16, 6, WHITE)  # Harmony forward node
    m.add_box(0.0, 0.055, -0.34, 0.025, 0.06, 0.025, DOCK_RING)  # Antenna/Dock highlight

    # 5. Columbus (+X) and Kibo (-X) lateral laboratory modules
    m.add_cylinder_x( 0.17, -0.02, 0.22, 0.052, 0.22, 6, WHITE)
    m.add_cylinder_x(-0.19, -0.02, 0.22, 0.055, 0.26, 6, WHITE)
    m.add_panel_xz(-0.22, -0.02, 0.33, 0.16, 0.10, SILVER) # Kibo exposed facility

    return m


def build_tiangong():
    m = MeshBuilder("MODEL_TIANGONG")
    WHITE      = (245, 247, 252)
    SILVER     = (195, 205, 220)
    DARK_FRAME = (105, 115, 130)
    GOLD_SOLAR = (248, 175, 40)
    ACCENT_BLU = (85, 150, 245)

    # 1. Tianhe Core Module along Z (-0.35 to +0.25) + Node Sphere/Box at +0.28
    m.add_cylinder_z(0.0, 0.0, -0.05, 0.072, 0.56, 6, WHITE)
    m.add_box(0.0, 0.0, 0.27, 0.13, 0.13, 0.13, WHITE) # Node hub
    # Tianzhou cargo docked aft (-Z)
    m.add_cylinder_z(0.0, 0.0, -0.45, 0.058, 0.24, 6, SILVER)
    # Shenzhou crewed spacecraft docked forward (+Z)
    m.add_cylinder_z(0.0, 0.0,  0.46, 0.050, 0.24, 6, WHITE)
    m.add_panel_xz(-0.14, 0.0, 0.48, 0.16, 0.06, ACCENT_BLU)
    m.add_panel_xz( 0.14, 0.0, 0.48, 0.16, 0.06, ACCENT_BLU)

    # 2. Wentian (+X) and Mengtian (-X) Lab Modules forming iconic T-shape
    m.add_cylinder_x( 0.28, 0.0, 0.27, 0.068, 0.44, 6, WHITE)
    m.add_cylinder_x(-0.28, 0.0, 0.27, 0.068, 0.44, 6, WHITE)

    # 3. Massive double-ended flexible golden solar wings on Wentian & Mengtian tips
    for sx in (-0.54, 0.54):
        m.add_box(sx, 0.0, 0.27, 0.04, 0.03, 0.10, DARK_FRAME)
        m.add_split_solar_wing(sx, 0.01,  0.60, 0.22, 0.56, 0.025, GOLD_SOLAR, DARK_FRAME)
        m.add_split_solar_wing(sx, 0.01, -0.06, 0.22, 0.56, 0.025, GOLD_SOLAR, DARK_FRAME)

    # 4. Tianhe smaller core solar wings
    m.add_panel_xz(-0.24, 0.0, -0.14, 0.30, 0.11, GOLD_SOLAR)
    m.add_panel_xz( 0.24, 0.0, -0.14, 0.30, 0.11, GOLD_SOLAR)

    return m


def emit_header(models, out_path):
    lines = []
    lines.append("#ifndef SAT_MODELS_DATA_H")
    lines.append("#define SAT_MODELS_DATA_H")
    lines.append("")
    lines.append("#include <Arduino.h>")
    lines.append("")
    lines.append("struct SatVec3f { float x, y, z; };")
    lines.append("struct SatTriFace3D {")
    lines.append("    uint16_t i0, i1, i2;")
    lines.append("    uint8_t r, g, b;")
    lines.append("    uint8_t flags;")
    lines.append("};")
    lines.append("")
    lines.append("struct SatModel3DDef {")
    lines.append("    const SatVec3f* verts;")
    lines.append("    uint16_t vertCount;")
    lines.append("    const SatTriFace3D* faces;")
    lines.append("    uint16_t faceCount;")
    lines.append("};")
    lines.append("")

    for m in models:
        lines.append(f"// {m.name}: {len(m.verts)} verts, {len(m.faces)} faces")
        lines.append(f"static const SatVec3f {m.name}_VERTS[] PROGMEM = {{")
        for x, y, z in m.verts:
            lines.append(f"    {{{x:.4f}f, {y:.4f}f, {z:.4f}f}},")
        lines.append("};")
        lines.append(f"static const SatTriFace3D {m.name}_FACES[] PROGMEM = {{")
        for i0, i1, i2, r, g, b, fl in m.faces:
            lines.append(f"    {{{i0}, {i1}, {i2}, {r}, {g}, {b}, {fl}}},")
        lines.append("};")
        lines.append(f"static const SatModel3DDef {m.name}_DEF = {{")
        lines.append(f"    {m.name}_VERTS, {len(m.verts)}, {m.name}_FACES, {len(m.faces)}")
        lines.append("};")
        lines.append("")

    lines.append("#endif // SAT_MODELS_DATA_H")
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print(f"Generated {out_path}")
    for m in models:
        size_kb = (len(m.verts) * 12 + len(m.faces) * 10) / 1024.0
        print(f"  {m.name}: {len(m.verts)} verts, {len(m.faces)} tris (~{size_kb:.2f} KB Flash)")


if __name__ == "__main__":
    iss = build_iss()
    tiangong = build_tiangong()
    emit_header([iss, tiangong], os.path.join("src", "core", "sat_models_data.h"))

