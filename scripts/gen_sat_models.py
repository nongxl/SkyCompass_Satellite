#!/usr/bin/env python3
"""
Generate PROGMEM Low-Poly 3D satellite models header: src/core/sat_models_data.h
Faithful proportion & color layout based on NASA official ISS & CSS (Tiangong) configurations.
Supports both triangles and crisp 3D structural lines (trusses, solar masts, antennas, radiator folds).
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
        self.lines = []

    def add_vert(self, x, y, z):
        idx = len(self.verts)
        self.verts.append((float(x), float(y), float(z)))
        return idx

    def add_line(self, i0, i1, rgb):
        self.lines.append((i0, i1, rgb[0], rgb[1], rgb[2]))

    def add_line_pts(self, x0, y0, z0, x1, y1, z1, rgb):
        i0 = self.add_vert(x0, y0, z0)
        i1 = self.add_vert(x1, y1, z1)
        self.add_line(i0, i1, rgb)

    def add_tri(self, i0, i1, i2, rgb, flags=0):
        self.faces.append((i0, i1, i2, rgb[0], rgb[1], rgb[2], flags))

    def add_quad(self, i0, i1, i2, i3, rgb, flags=0):
        self.add_tri(i0, i1, i2, rgb, flags)
        self.add_tri(i0, i2, i3, rgb, flags)

    def add_box(self, cx, cy, cz, sx, sy, sz, rgb, flags=0):
        hx, hy, hz = sx * 0.5, sy * 0.5, sz * 0.5
        v0 = self.add_vert(cx - hx, cy - hy, cz - hz)
        v1 = self.add_vert(cx + hx, cy - hy, cz - hz)
        v2 = self.add_vert(cx + hx, cy + hy, cz - hz)
        v3 = self.add_vert(cx - hx, cy + hy, cz - hz)
        v4 = self.add_vert(cx - hx, cy - hy, cz + hz)
        v5 = self.add_vert(cx + hx, cy - hy, cz + hz)
        v6 = self.add_vert(cx + hx, cy + hy, cz + hz)
        v7 = self.add_vert(cx - hx, cy + hy, cz + hz)
        self.add_quad(v4, v5, v6, v7, rgb, flags) # +Z
        self.add_quad(v1, v0, v3, v2, rgb, flags) # -Z
        self.add_quad(v3, v7, v6, v2, rgb, flags) # +Y
        self.add_quad(v0, v1, v5, v4, rgb, flags) # -Y
        self.add_quad(v1, v2, v6, v5, rgb, flags) # +X
        self.add_quad(v0, v4, v7, v3, rgb, flags) # -X

    def add_panel_xz(self, cx, cy, cz, sx, sz, rgb, flags=(FLAG_DOUBLE_SIDED | FLAG_SPECULAR), border_rgb=None):
        hx, hz = sx * 0.5, sz * 0.5
        v0 = self.add_vert(cx - hx, cy, cz - hz)
        v1 = self.add_vert(cx + hx, cy, cz - hz)
        v2 = self.add_vert(cx + hx, cy, cz + hz)
        v3 = self.add_vert(cx - hx, cy, cz + hz)
        self.add_quad(v0, v1, v2, v3, rgb, flags)
        if border_rgb is not None:
            self.add_line(v0, v1, border_rgb)
            self.add_line(v1, v2, border_rgb)
            self.add_line(v2, v3, border_rgb)
            self.add_line(v3, v0, border_rgb)

    def add_iss_saw(self, cx, cy, cz, span_x, chord_z, gap_x, rgb_gold, rgb_mast, rgb_edge):
        # Central silver deployment mast line along Z
        self.add_line_pts(cx, cy, cz - chord_z * 0.52, cx, cy, cz + chord_z * 0.52, rgb_mast)
        blade_w = (span_x - gap_x) * 0.5
        self.add_panel_xz(cx - (gap_x * 0.5 + blade_w * 0.5), cy, cz, blade_w, chord_z, rgb_gold,
                          FLAG_DOUBLE_SIDED | FLAG_SPECULAR, rgb_edge)
        self.add_panel_xz(cx + (gap_x * 0.5 + blade_w * 0.5), cy, cz, blade_w, chord_z, rgb_gold,
                          FLAG_DOUBLE_SIDED | FLAG_SPECULAR, rgb_edge)

    def add_cylinder_z(self, cx, cy, cz, radius, length, segs, rgb):
        hz = length * 0.5
        ring_front = []
        ring_back = []
        for i in range(segs):
            a = 2.0 * math.pi * i / segs + (math.pi / segs)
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
            a = 2.0 * math.pi * i / segs + (math.pi / segs)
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
    """
    Faithful NASA ISS proportions:
    - Long slender Integrated Truss spanning X: -1.02 .. +1.02
    - 8 long, narrow gold-bronze SAW blankets on outer truss (P4/P6 & S4/S6)
    - 6 crisp pure-white Thermal Control Radiators centered aft of S1/P1 truss
    - Central USOS & Russian Segment (ROS) spine along Z with Columbus/Kibo lateral labs
      and iconic Russian blue solar wings + Prichal/Nauka tail node
    """
    m = MeshBuilder("MODEL_ISS")
    WHITE       = (244, 246, 250)
    SILVER      = (196, 204, 216)
    TRUSS_GRAY  = (145, 154, 168)
    GOLD_LIGHT  = (216, 170, 68)
    GOLD_EDGE   = (140, 108, 42)
    MAST_SILVER = (210, 216, 224)
    RAD_WHITE   = (246, 248, 252)
    RAD_FOLD    = (165, 172, 184)
    ROS_BLUE    = (82, 128, 198)
    ROS_EDGE    = (165, 185, 215)
    DARK_DETAIL = (95, 105, 120)

    # 1. Integrated Truss Structure (-1.02 to +1.02 along X, slender & crisp)
    m.add_box(0.0, 0.0, 0.0, 2.02, 0.028, 0.036, SILVER)
    m.add_box(0.0, 0.018, 0.0, 0.42, 0.032, 0.052, WHITE)        # S0/P1/S1 central truss core
    m.add_box(0.0, 0.065, -0.04, 0.065, 0.075, 0.065, SILVER)    # Z1 Truss dorsal tower
    # Truss structural line highlights (rotary joints SARJ at ±0.56)
    m.add_line_pts(-1.02, 0.02, 0.0, 1.02, 0.02, 0.0, TRUSS_GRAY)
    m.add_box(-0.56, 0.0, 0.0, 0.03, 0.045, 0.055, DARK_DETAIL)
    m.add_box( 0.56, 0.0, 0.0, 0.03, 0.045, 0.055, DARK_DETAIL)

    # 2. 4 Pairs (8 Wings) of long narrow Solar Array Wings on outer P4/P6 (-0.90, -0.68) & S4/S6 (+0.68, +0.90)
    for sx in (-0.91, -0.69, 0.69, 0.91):
        m.add_iss_saw(sx, 0.005,  0.34, 0.145, 0.58, 0.020, GOLD_LIGHT, MAST_SILVER, GOLD_EDGE)
        m.add_iss_saw(sx, 0.005, -0.34, 0.145, 0.58, 0.020, GOLD_LIGHT, MAST_SILVER, GOLD_EDGE)

    # 3. 6 Pure-White Thermal Control Radiators (3 on P1, 3 on S1 extending -Z)
    for rx in (-0.38, -0.27, -0.16, 0.16, 0.27, 0.38):
        m.add_panel_xz(rx, 0.012, -0.20, 0.072, 0.30, RAD_WHITE, FLAG_DOUBLE_SIDED, RAD_FOLD)
        # Subtle fold ribs across radiator
        m.add_line_pts(rx - 0.032, 0.015, -0.15, rx + 0.032, 0.015, -0.15, RAD_FOLD)
        m.add_line_pts(rx - 0.032, 0.015, -0.25, rx + 0.032, 0.015, -0.25, RAD_FOLD)

    # 4. US Orbital Segment (USOS) along +Z / Center
    m.add_cylinder_z(0.0, -0.025,  0.08, 0.048, 0.34, 4, WHITE)  # Destiny Lab + Unity Node
    m.add_cylinder_z(0.0, -0.025,  0.32, 0.046, 0.16, 4, WHITE)  # Harmony (Node 2)
    m.add_box(0.0, -0.025, 0.43, 0.032, 0.032, 0.07, SILVER)     # Forward Docking PMA-2
    m.add_box(-0.07, -0.065, 0.02, 0.055, 0.045, 0.07, SILVER)   # Quest Airlock

    # Columbus (+X) and Kibo (-X + Exposed Facility)
    m.add_cylinder_x( 0.12, -0.025, 0.30, 0.040, 0.18, 4, WHITE)
    m.add_cylinder_x(-0.14, -0.025, 0.30, 0.042, 0.22, 4, WHITE)
    m.add_panel_xz(-0.22, -0.025, 0.38, 0.13, 0.07, SILVER, FLAG_DOUBLE_SIDED, TRUSS_GRAY)

    # 5. Russian Orbital Segment (ROS) extending aft (-Z) with blue solar arrays & Prichal sphere/node
    m.add_cylinder_z(0.0, -0.028, -0.22, 0.044, 0.28, 4, WHITE)  # Zarya (FGB)
    m.add_cylinder_z(0.0, -0.028, -0.46, 0.040, 0.24, 4, SILVER) # Zvezda (Service Module)
    m.add_cylinder_z(0.0, -0.105, -0.34, 0.034, 0.16, 4, WHITE)  # Nauka / Rassvet nadir stack
    m.add_box(0.0, -0.175, -0.34, 0.055, 0.055, 0.055, SILVER)   # Prichal spherical node

    # Russian blue solar wings on Zvezda & Zarya
    m.add_panel_xz(-0.14, -0.028, -0.46, 0.18, 0.065, ROS_BLUE, FLAG_DOUBLE_SIDED, ROS_EDGE)
    m.add_panel_xz( 0.14, -0.028, -0.46, 0.18, 0.065, ROS_BLUE, FLAG_DOUBLE_SIDED, ROS_EDGE)
    m.add_panel_xz(-0.11, -0.028, -0.22, 0.12, 0.055, ROS_BLUE, FLAG_DOUBLE_SIDED, ROS_EDGE)
    m.add_panel_xz( 0.11, -0.028, -0.22, 0.12, 0.055, ROS_BLUE, FLAG_DOUBLE_SIDED, ROS_EDGE)
    # Aft docking antennas
    m.add_line_pts(0.0, -0.028, -0.58, -0.08, 0.04, -0.65, SILVER)
    m.add_line_pts(0.0, -0.028, -0.58,  0.08, 0.04, -0.65, SILVER)

    return m


def build_tiangong():
    """
    Faithful China Space Station (Tiangong / CSS) proportions:
    - Compact bold T-shaped white pressurized modules (Tianhe + Wentian + Mengtian)
    - ONLY 2 massive flexible golden solar wings on Wentian/Mengtian outer tips (huge wing chord)
    - Smaller core-module wings + docked Shenzhou & Tianzhou spacecraft
    """
    m = MeshBuilder("MODEL_TIANGONG")
    WHITE       = (246, 248, 252)
    SILVER      = (196, 205, 220)
    GOLD_WING   = (245, 182, 48)
    GOLD_EDGE   = (165, 118, 32)
    DARK_RING   = (100, 110, 125)
    CRAFT_BLUE  = (80, 142, 230)
    CRAFT_EDGE  = (170, 195, 235)

    # 1. Tianhe Core Module along Z (-0.34 .. +0.26) + Forward Node Hub (+0.28)
    m.add_cylinder_z(0.0, 0.0, -0.04, 0.068, 0.56, 4, WHITE)
    m.add_box(0.0, 0.0, 0.28, 0.135, 0.135, 0.135, WHITE)       # Spherical-octagonal Node Hub
    m.add_box(0.0, 0.0, 0.19, 0.145, 0.145, 0.025, DARK_RING)   # Docking collar

    # Tianzhou Cargo Spacecraft docked aft (-Z)
    m.add_cylinder_z(0.0, 0.0, -0.44, 0.056, 0.24, 4, SILVER)
    m.add_panel_xz(-0.14, 0.0, -0.46, 0.15, 0.055, CRAFT_BLUE, FLAG_DOUBLE_SIDED, CRAFT_EDGE)
    m.add_panel_xz( 0.14, 0.0, -0.46, 0.15, 0.055, CRAFT_BLUE, FLAG_DOUBLE_SIDED, CRAFT_EDGE)

    # Shenzhou Crewed Spacecraft docked forward (+Z)
    m.add_cylinder_z(0.0, 0.0, 0.48, 0.048, 0.24, 4, WHITE)
    m.add_panel_xz(-0.14, 0.0, 0.50, 0.16, 0.055, CRAFT_BLUE, FLAG_DOUBLE_SIDED, CRAFT_EDGE)
    m.add_panel_xz( 0.14, 0.0, 0.50, 0.16, 0.055, CRAFT_BLUE, FLAG_DOUBLE_SIDED, CRAFT_EDGE)

    # 2. Wentian (+X) and Mengtian (-X) Lab Modules forming iconic T-shape
    m.add_cylinder_x( 0.30, 0.0, 0.28, 0.065, 0.46, 4, WHITE)
    m.add_cylinder_x(-0.30, 0.0, 0.28, 0.065, 0.46, 4, WHITE)

    # 3. Massive Flexible Golden Solar Wings ONLY at Wentian & Mengtian outer tips (±0.57)
    for sx in (-0.57, 0.57):
        m.add_box(sx, 0.0, 0.28, 0.045, 0.045, 0.09, DARK_RING)
        m.add_line_pts(sx, 0.005, -0.34, sx, 0.005, 0.90, SILVER)
        m.add_panel_xz(sx, 0.005,  0.63, 0.22, 0.58, GOLD_WING, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, GOLD_EDGE)
        m.add_panel_xz(sx, 0.005, -0.07, 0.22, 0.58, GOLD_WING, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, GOLD_EDGE)

    # 4. Tianhe Mid-section Solar Wings
    m.add_panel_xz(-0.24, 0.0, -0.15, 0.28, 0.10, GOLD_WING, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, GOLD_EDGE)
    m.add_panel_xz( 0.24, 0.0, -0.15, 0.28, 0.10, GOLD_WING, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, GOLD_EDGE)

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
    lines.append("struct SatLine3D {")
    lines.append("    uint16_t i0, i1;")
    lines.append("    uint8_t r, g, b;")
    lines.append("};")
    lines.append("")
    lines.append("struct SatModel3DDef {")
    lines.append("    const SatVec3f* verts;")
    lines.append("    uint16_t vertCount;")
    lines.append("    const SatTriFace3D* faces;")
    lines.append("    uint16_t faceCount;")
    lines.append("    const SatLine3D* lines;")
    lines.append("    uint16_t lineCount;")
    lines.append("};")
    lines.append("")

    for m in models:
        lines.append(f"// {m.name}: {len(m.verts)} verts, {len(m.faces)} faces, {len(m.lines)} lines")
        lines.append(f"static const SatVec3f {m.name}_VERTS[] PROGMEM = {{")
        for x, y, z in m.verts:
            lines.append(f"    {{{x:.4f}f, {y:.4f}f, {z:.4f}f}},")
        lines.append("};")
        lines.append(f"static const SatTriFace3D {m.name}_FACES[] PROGMEM = {{")
        for i0, i1, i2, r, g, b, fl in m.faces:
            lines.append(f"    {{{i0}, {i1}, {i2}, {r}, {g}, {b}, {fl}}},")
        lines.append("};")
        lines.append(f"static const SatLine3D {m.name}_LINES[] PROGMEM = {{")
        if len(m.lines) > 0:
            for i0, i1, r, g, b in m.lines:
                lines.append(f"    {{{i0}, {i1}, {r}, {g}, {b}}},")
        else:
            lines.append("    {0, 0, 0, 0, 0},")
        lines.append("};")
        lines.append(f"static const SatModel3DDef {m.name}_DEF = {{")
        lines.append(f"    {m.name}_VERTS, {len(m.verts)}, {m.name}_FACES, {len(m.faces)}, {m.name}_LINES, {len(m.lines)}")
        lines.append("};")
        lines.append("")

    lines.append("#endif // SAT_MODELS_DATA_H")
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print(f"Generated {out_path}")
    for m in models:
        size_kb = (len(m.verts) * 12 + len(m.faces) * 10 + len(m.lines) * 8) / 1024.0
        print(f"  {m.name}: {len(m.verts)} verts, {len(m.faces)} tris, {len(m.lines)} lines (~{size_kb:.2f} KB Flash)")


if __name__ == "__main__":
    iss = build_iss()
    tiangong = build_tiangong()
    emit_header([iss, tiangong], os.path.join("src", "core", "sat_models_data.h"))
