#!/usr/bin/env python3
"""
Generate PROGMEM Low-Poly 3D satellite models header: src/core/sat_models_data.h
Covers all Encyclopedia SatIconType categories plus dedicated models for ISS, Tiangong, and JWST.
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
        self.add_quad(v4, v5, v6, v7, rgb, flags)
        self.add_quad(v1, v0, v3, v2, rgb, flags)
        self.add_quad(v3, v7, v6, v2, rgb, flags)
        self.add_quad(v0, v1, v5, v4, rgb, flags)
        self.add_quad(v1, v2, v6, v5, rgb, flags)
        self.add_quad(v0, v4, v7, v3, rgb, flags)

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

    def add_panel_xy(self, cx, cy, cz, sx, sy, rgb, flags=(FLAG_DOUBLE_SIDED | FLAG_SPECULAR), border_rgb=None):
        hx, hy = sx * 0.5, sy * 0.5
        v0 = self.add_vert(cx - hx, cy - hy, cz)
        v1 = self.add_vert(cx + hx, cy - hy, cz)
        v2 = self.add_vert(cx + hx, cy + hy, cz)
        v3 = self.add_vert(cx - hx, cy + hy, cz)
        self.add_quad(v0, v1, v2, v3, rgb, flags)
        if border_rgb is not None:
            self.add_line(v0, v1, border_rgb)
            self.add_line(v1, v2, border_rgb)
            self.add_line(v2, v3, border_rgb)
            self.add_line(v3, v0, border_rgb)

    def add_iss_saw(self, cx, cy, cz, span_x, chord_z, gap_x, rgb_gold, rgb_mast, rgb_edge):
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

    def add_cylinder_y(self, cx, cy, cz, radius, length, segs, rgb):
        hy = length * 0.5
        ring_t = []
        ring_b = []
        for i in range(segs):
            a = 2.0 * math.pi * i / segs + (math.pi / segs)
            px = cx + radius * math.cos(a)
            pz = cz + radius * math.sin(a)
            ring_t.append(self.add_vert(px, cy + hy, pz))
            ring_b.append(self.add_vert(px, cy - hy, pz))
        ct = self.add_vert(cx, cy + hy, cz)
        cb = self.add_vert(cx, cy - hy, cz)
        for i in range(segs):
            ni = (i + 1) % segs
            self.add_quad(ring_b[i], ring_t[i], ring_t[ni], ring_b[ni], rgb)
            self.add_tri(ct, ring_t[i], ring_t[ni], rgb)
            self.add_tri(cb, ring_b[ni], ring_b[i], rgb)

    def add_cone_y(self, cx, cy_base, cz, radius, height, segs, rgb, flags=0):
        ring = []
        for i in range(segs):
            a = 2.0 * math.pi * i / segs
            ring.append(self.add_vert(cx + radius * math.cos(a), cy_base, cz + radius * math.sin(a)))
        tip = self.add_vert(cx, cy_base + height, cz)
        base_c = self.add_vert(cx, cy_base, cz)
        for i in range(segs):
            ni = (i + 1) % segs
            self.add_tri(ring[i], tip, ring[ni], rgb, flags)
            self.add_tri(base_c, ring[ni], ring[i], rgb, flags)


def build_iss():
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

    m.add_box(0.0, 0.0, 0.0, 2.02, 0.028, 0.036, SILVER)
    m.add_box(0.0, 0.018, 0.0, 0.42, 0.032, 0.052, WHITE)
    m.add_box(0.0, 0.065, -0.04, 0.065, 0.075, 0.065, SILVER)
    m.add_line_pts(-1.02, 0.02, 0.0, 1.02, 0.02, 0.0, TRUSS_GRAY)
    m.add_box(-0.56, 0.0, 0.0, 0.03, 0.045, 0.055, DARK_DETAIL)
    m.add_box( 0.56, 0.0, 0.0, 0.03, 0.045, 0.055, DARK_DETAIL)

    for sx in (-0.91, -0.69, 0.69, 0.91):
        m.add_iss_saw(sx, 0.005,  0.34, 0.145, 0.58, 0.020, GOLD_LIGHT, MAST_SILVER, GOLD_EDGE)
        m.add_iss_saw(sx, 0.005, -0.34, 0.145, 0.58, 0.020, GOLD_LIGHT, MAST_SILVER, GOLD_EDGE)

    for rx in (-0.38, -0.27, -0.16, 0.16, 0.27, 0.38):
        m.add_panel_xz(rx, 0.012, -0.20, 0.072, 0.30, RAD_WHITE, FLAG_DOUBLE_SIDED, RAD_FOLD)
        m.add_line_pts(rx - 0.032, 0.015, -0.15, rx + 0.032, 0.015, -0.15, RAD_FOLD)
        m.add_line_pts(rx - 0.032, 0.015, -0.25, rx + 0.032, 0.015, -0.25, RAD_FOLD)

    m.add_cylinder_z(0.0, -0.025,  0.08, 0.048, 0.34, 4, WHITE)
    m.add_cylinder_z(0.0, -0.025,  0.32, 0.046, 0.16, 4, WHITE)
    m.add_box(0.0, -0.025, 0.43, 0.032, 0.032, 0.07, SILVER)
    m.add_box(-0.07, -0.065, 0.02, 0.055, 0.045, 0.07, SILVER)

    m.add_cylinder_x( 0.12, -0.025, 0.30, 0.040, 0.18, 4, WHITE)
    m.add_cylinder_x(-0.14, -0.025, 0.30, 0.042, 0.22, 4, WHITE)
    m.add_panel_xz(-0.22, -0.025, 0.38, 0.13, 0.07, SILVER, FLAG_DOUBLE_SIDED, TRUSS_GRAY)

    m.add_cylinder_z(0.0, -0.028, -0.22, 0.044, 0.28, 4, WHITE)
    m.add_cylinder_z(0.0, -0.028, -0.46, 0.040, 0.24, 4, SILVER)
    m.add_cylinder_z(0.0, -0.105, -0.34, 0.034, 0.16, 4, WHITE)
    m.add_box(0.0, -0.175, -0.34, 0.055, 0.055, 0.055, SILVER)

    m.add_panel_xz(-0.14, -0.028, -0.46, 0.18, 0.065, ROS_BLUE, FLAG_DOUBLE_SIDED, ROS_EDGE)
    m.add_panel_xz( 0.14, -0.028, -0.46, 0.18, 0.065, ROS_BLUE, FLAG_DOUBLE_SIDED, ROS_EDGE)
    m.add_panel_xz(-0.11, -0.028, -0.22, 0.12, 0.055, ROS_BLUE, FLAG_DOUBLE_SIDED, ROS_EDGE)
    m.add_panel_xz( 0.11, -0.028, -0.22, 0.12, 0.055, ROS_BLUE, FLAG_DOUBLE_SIDED, ROS_EDGE)
    m.add_line_pts(0.0, -0.028, -0.58, -0.08, 0.04, -0.65, SILVER)
    m.add_line_pts(0.0, -0.028, -0.58,  0.08, 0.04, -0.65, SILVER)
    return m


def build_tiangong():
    m = MeshBuilder("MODEL_TIANGONG")
    WHITE       = (246, 248, 252)
    SILVER      = (196, 205, 220)
    GOLD_WING   = (245, 182, 48)
    GOLD_EDGE   = (165, 118, 32)
    DARK_RING   = (100, 110, 125)
    CRAFT_BLUE  = (80, 142, 230)
    CRAFT_EDGE  = (170, 195, 235)

    m.add_cylinder_z(0.0, 0.0, -0.04, 0.068, 0.56, 4, WHITE)
    m.add_box(0.0, 0.0, 0.28, 0.135, 0.135, 0.135, WHITE)
    m.add_box(0.0, 0.0, 0.19, 0.145, 0.145, 0.025, DARK_RING)

    m.add_cylinder_z(0.0, 0.0, -0.44, 0.056, 0.24, 4, SILVER)
    m.add_panel_xz(-0.14, 0.0, -0.46, 0.15, 0.055, CRAFT_BLUE, FLAG_DOUBLE_SIDED, CRAFT_EDGE)
    m.add_panel_xz( 0.14, 0.0, -0.46, 0.15, 0.055, CRAFT_BLUE, FLAG_DOUBLE_SIDED, CRAFT_EDGE)

    m.add_cylinder_z(0.0, 0.0, 0.48, 0.048, 0.24, 4, WHITE)
    m.add_panel_xz(-0.14, 0.0, 0.50, 0.16, 0.055, CRAFT_BLUE, FLAG_DOUBLE_SIDED, CRAFT_EDGE)
    m.add_panel_xz( 0.14, 0.0, 0.50, 0.16, 0.055, CRAFT_BLUE, FLAG_DOUBLE_SIDED, CRAFT_EDGE)

    m.add_cylinder_x( 0.30, 0.0, 0.28, 0.065, 0.46, 4, WHITE)
    m.add_cylinder_x(-0.30, 0.0, 0.28, 0.065, 0.46, 4, WHITE)

    for sx in (-0.57, 0.57):
        m.add_box(sx, 0.0, 0.28, 0.045, 0.045, 0.09, DARK_RING)
        m.add_line_pts(sx, 0.005, -0.34, sx, 0.005, 0.90, SILVER)
        m.add_panel_xz(sx, 0.005,  0.63, 0.22, 0.58, GOLD_WING, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, GOLD_EDGE)
        m.add_panel_xz(sx, 0.005, -0.07, 0.22, 0.58, GOLD_WING, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, GOLD_EDGE)

    m.add_panel_xz(-0.24, 0.0, -0.15, 0.28, 0.10, GOLD_WING, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, GOLD_EDGE)
    m.add_panel_xz( 0.24, 0.0, -0.15, 0.28, 0.10, GOLD_WING, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, GOLD_EDGE)
    return m


def build_telescope():
    # Hubble Space Telescope: silver/white barrel, angled aperture door, dual blue-gold solar arrays
    m = MeshBuilder("MODEL_TELESCOPE")
    SILVER    = (220, 226, 236)
    WHITE     = (244, 247, 252)
    DARK_INT  = (40, 48, 62)
    GOLD_FOIL = (232, 178, 55)
    SOL_BLUE  = (62, 118, 215)
    SOL_EDGE  = (170, 200, 240)

    # Main optical barrel along Z
    m.add_cylinder_z(0.0, 0.0, 0.05, 0.20, 0.72, 8, SILVER)
    # Aft equipment bay (wider silver-gold ring)
    m.add_cylinder_z(0.0, 0.0, -0.36, 0.24, 0.24, 8, WHITE)
    m.add_box(0.0, 0.0, -0.49, 0.26, 0.26, 0.04, GOLD_FOIL)
    # Dark interior mirror baffle at front +Z
    m.add_panel_xy(0.0, 0.0, 0.415, 0.26, 0.26, DARK_INT, 0)
    # Iconic open aperture door hinged upward
    v0 = m.add_vert(-0.16, 0.18, 0.41)
    v1 = m.add_vert( 0.16, 0.18, 0.41)
    v2 = m.add_vert( 0.16, 0.38, 0.58)
    v3 = m.add_vert(-0.16, 0.38, 0.58)
    m.add_quad(v0, v1, v2, v3, WHITE, FLAG_DOUBLE_SIDED)
    m.add_line(v0, v3, SILVER)
    m.add_line(v1, v2, SILVER)

    # Symmetrical double solar arrays along X
    m.add_line_pts(-0.88, 0.0, 0.0, 0.88, 0.0, 0.0, SILVER)
    m.add_panel_xz(-0.56, 0.0, 0.0, 0.62, 0.24, SOL_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOL_EDGE)
    m.add_panel_xz( 0.56, 0.0, 0.0, 0.62, 0.24, SOL_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOL_EDGE)
    # High-gain antennas sticking up/down
    m.add_line_pts(0.0, 0.20, -0.15, 0.0, 0.48, -0.15, SILVER)
    m.add_line_pts(0.0, -0.20, -0.15, 0.0, -0.45, -0.15, SILVER)
    return m


def build_roman():
    # Nancy Grace Roman Space Telescope (NGRST, formerly WFIRST)
    # Distinctive architecture:
    # 1. Main cylindrical Outer Barrel Assembly (OBA) along Z with angled sunshade front collar
    # 2. Semi-cylindrical curved Solar Array Sun Shield (SASS) wrapping around one side (+X / +Y)
    # 3. Outer solar array wings flush on the shield
    # 4. Large aft Instrument Carrier (WFI Wide Field Instrument & CGI Coronagraph boxes)
    # 5. Service Module bus (hex/oct) with high gain antenna boom and deployable solar panel
    m = MeshBuilder("MODEL_ROMAN")
    WHITE_BARREL = (245, 248, 252)
    SILVER_RING  = (200, 208, 222)
    DARK_BAFFLE  = (32, 38, 48)
    GOLD_FOIL    = (235, 180, 50)
    GOLD_EDGE    = (175, 125, 25)
    SOLAR_BLUE   = (50, 105, 210)
    SOLAR_EDGE   = (160, 195, 240)
    DARK_BUS     = (70, 78, 92)

    # 1. Main Optical Barrel (OBA) along Z (center at z=0.08, r=0.20, len=0.62)
    m.add_cylinder_z(0.0, 0.0, 0.08, 0.20, 0.62, 8, WHITE_BARREL)
    # Dark interior aperture baffle at front +Z
    m.add_panel_xy(0.0, 0.0, 0.39, 0.26, 0.26, DARK_BAFFLE, 0)
    # Angled front aperture sunshade (visibly angled forward on the sun-shield side +Y)
    v_top_l = m.add_vert(-0.16, 0.20, 0.52)
    v_top_r = m.add_vert( 0.16, 0.20, 0.52)
    v_btm_r = m.add_vert( 0.16, -0.16, 0.39)
    v_btm_l = m.add_vert(-0.16, -0.16, 0.39)
    m.add_line(v_top_l, v_top_r, SILVER_RING)
    m.add_line(v_top_r, v_btm_r, SILVER_RING)
    m.add_line(v_btm_r, v_btm_l, SILVER_RING)
    m.add_line(v_btm_l, v_top_l, SILVER_RING)
    # Sunshade top lip panel
    v_lip_l = m.add_vert(-0.16, 0.20, 0.39)
    v_lip_r = m.add_vert( 0.16, 0.20, 0.39)
    m.add_quad(v_lip_l, v_lip_r, v_top_r, v_top_l, WHITE_BARREL, FLAG_DOUBLE_SIDED)

    # 2. Solar Array Sun Shield (SASS) - Mounted on +Y side, wrapping around barrel
    # Curved/faceted multi-layer shield backing + dark blue solar array panels
    # Center segment
    m.add_panel_xz(0.0, 0.24, 0.08, 0.38, 0.70, SOLAR_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOLAR_EDGE)
    # Angled wing segments flanking the shield
    # Left wing angled around barrel (-X)
    v_s0 = m.add_vert(-0.19, 0.24, -0.27)
    v_s1 = m.add_vert(-0.19, 0.24,  0.43)
    v_s2 = m.add_vert(-0.35, 0.12,  0.43)
    v_s3 = m.add_vert(-0.35, 0.12, -0.27)
    m.add_quad(v_s0, v_s1, v_s2, v_s3, SOLAR_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR)
    m.add_line(v_s1, v_s2, SOLAR_EDGE)
    m.add_line(v_s2, v_s3, SOLAR_EDGE)
    # Right wing angled around barrel (+X)
    v_r0 = m.add_vert(0.19, 0.24, -0.27)
    v_r1 = m.add_vert(0.19, 0.24,  0.43)
    v_r2 = m.add_vert(0.35, 0.12,  0.43)
    v_r3 = m.add_vert(0.35, 0.12, -0.27)
    m.add_quad(v_r0, v_r3, v_r2, v_r1, SOLAR_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR)
    m.add_line(v_r1, v_r2, SOLAR_EDGE)
    m.add_line(v_r2, v_r3, SOLAR_EDGE)

    # Extra deployable solar wing at aft (+Y side extending backward)
    m.add_panel_xz(0.0, 0.25, -0.42, 0.44, 0.22, SOLAR_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOLAR_EDGE)

    # 3. Aft Instrument Carrier (Wide Field Instrument WFI & Coronagraph CGI)
    # Prominent boxy instruments wrapped in multilayer golden Kapton insulation
    m.add_box(0.0, -0.06, -0.30, 0.38, 0.26, 0.22, GOLD_FOIL)
    m.add_box(0.14, -0.08, -0.24, 0.16, 0.16, 0.18, SILVER_RING) # Radiator / CGI bench

    # 4. Spacecraft Bus / Service Module (Hexagonal aft section along Z)
    m.add_cylinder_z(0.0, 0.0, -0.48, 0.24, 0.16, 6, DARK_BUS)
    # Solar panel / deployable sunshield boom & Ka-band High-Gain Antenna (HGA)
    m.add_line_pts(0.0, -0.18, -0.46, 0.0, -0.42, -0.52, SILVER_RING)
    m.add_cone_y(0.0, -0.42, -0.52, 0.12, -0.06, 6, WHITE_BARREL, FLAG_DOUBLE_SIDED)

    return m


def build_gaia():
    # Gaia Space Observatory (ESA Astrometry Flagship)
    # Distinctive architecture:
    # 1. Iconic 10-meter deployable circular sunshield skirt (looks like a wide sunhat / flying saucer disc)
    #    with multi-faceted solar panels on its sunward bottom and thermal insulation on top.
    # 2. Central conical Payload Module (PLM) thermal tent on top (+Y).
    # 3. Two rectangular optical apertures / telescope viewports in the PLM dome.
    # 4. Service Module (SVM) hexagonal base underneath the sunshield.
    m = MeshBuilder("MODEL_GAIA")
    SKIRT_TOP   = (225, 230, 240) # Silver-white thermal cover
    SKIRT_BTM   = (65, 115, 210)  # Dark blue solar array underside
    SKIRT_EDGE  = (160, 185, 225)
    DOME_WHITE  = (242, 246, 252) # Conical payload tent
    DOME_FRAME  = (180, 190, 205)
    APERTURE_DK = (25, 30, 42)    # Dark telescope optical openings
    SVM_DARK    = (60, 68, 80)     # Hexagonal service module
    GOLD_RAD    = (230, 175, 45)

    # 1. 10-meter Deployable Sunshield (12-sided wide flat cone skirt in X-Z plane at y = -0.06 to -0.10)
    # Outer radius = 0.88, inner hub radius = 0.32
    outer_pts = []
    inner_pts = []
    segs = 12
    for i in range(segs):
        a = 2.0 * math.pi * i / segs
        # Outer rim slightly drooped downward to form shallow conical sunhat
        outer_pts.append(m.add_vert(0.88 * math.cos(a), -0.10, 0.88 * math.sin(a)))
        inner_pts.append(m.add_vert(0.32 * math.cos(a), -0.05, 0.32 * math.sin(a)))

    for i in range(segs):
        ni = (i + 1) % segs
        # Top sunshield surface (silver insulation)
        m.add_quad(inner_pts[i], inner_pts[ni], outer_pts[ni], outer_pts[i], SKIRT_TOP)
        # Underside sunshield surface (solar cell array facing sun -Y)
        m.add_quad(inner_pts[ni], inner_pts[i], outer_pts[i], outer_pts[ni], SKIRT_BTM, FLAG_SPECULAR)
        # Outer perimeter rim wireframe
        m.add_line(outer_pts[i], outer_pts[ni], SKIRT_EDGE)
        # Radial folding strut seams
        m.add_line(inner_pts[i], outer_pts[i], SKIRT_EDGE)

    # 2. Central Conical Payload Module (PLM) - Thermal tent covering twin telescopes
    # Top flat cap at y = 0.38 (radius 0.20), bottom base at y = -0.05 (radius 0.32)
    top_pts = []
    for i in range(segs):
        a = 2.0 * math.pi * i / segs
        top_pts.append(m.add_vert(0.20 * math.cos(a), 0.38, 0.20 * math.sin(a)))

    c_top = m.add_vert(0.0, 0.38, 0.0)
    for i in range(segs):
        ni = (i + 1) % segs
        m.add_quad(inner_pts[i], top_pts[i], top_pts[ni], inner_pts[ni], DOME_WHITE)
        m.add_tri(c_top, top_pts[i], top_pts[ni], DOME_WHITE)

    # Two prominent rectangular telescope optical viewing apertures on the conical tent (+Z and angled)
    m.add_box(0.0, 0.20, 0.24, 0.12, 0.14, 0.03, APERTURE_DK)
    m.add_box(-0.18, 0.20, 0.12, 0.10, 0.14, 0.03, APERTURE_DK)

    # 3. Service Module (SVM) - Hexagonal bus beneath the shield at y = -0.22 (radius 0.26)
    m.add_cylinder_y(0.0, -0.16, 0.0, 0.26, 0.14, 6, SVM_DARK)
    m.add_cylinder_y(0.0, -0.25, 0.0, 0.18, 0.06, 6, GOLD_RAD)

    return m


def build_iridium():
    # Iridium NEXT Satellite (Iconic constellation architecture)
    # Distinctive architecture:
    # 1. Main boxy bus along Z/Y.
    # 2. Iconic triangular/trapezoidal Main Mission Antenna (MMA) facing nadir (down toward Earth -Y).
    #    This array of 3 angled panels created the famous Iridium Flare in Gen 1, modernized in NEXT.
    # 3. Dual high-aspect-ratio 1-axis deployable solar array wings extending along +/- X.
    # 4. Cross-link feeder antennas on the shoulders (+/- X/Z).
    m = MeshBuilder("MODEL_IRIDIUM")
    BUS_WHITE   = (244, 248, 252)
    BUS_SILVER  = (195, 205, 220)
    MMA_SILVER  = (220, 230, 245) # Highly reflective specular phased array
    MMA_FRAME   = (120, 135, 155)
    SOLAR_BLUE  = (40, 95, 205)
    SOLAR_EDGE  = (160, 195, 245)
    DARK_RAD    = (60, 68, 78)

    # 1. Main Spacecraft Bus (rectangular box centered at y = 0.05, sx=0.28, sy=0.42, sz=0.32)
    m.add_box(0.0, 0.05, 0.0, 0.28, 0.42, 0.32, BUS_WHITE)
    m.add_box(0.0, 0.05, -0.165, 0.22, 0.34, 0.02, DARK_RAD) # Aft radiator plate

    # 2. The Iconic Main Mission Antenna (MMA) phased-array panels facing nadir (-Y)
    # 3 angled antenna panels forming a triangle/trapezoid cluster under the spacecraft
    # Center-forward panel angled downward
    p_f0 = m.add_vert(-0.11, -0.16,  0.14)
    p_f1 = m.add_vert( 0.11, -0.16,  0.14)
    p_f2 = m.add_vert( 0.08, -0.36,  0.03)
    p_f3 = m.add_vert(-0.08, -0.36,  0.03)
    m.add_quad(p_f0, p_f1, p_f2, p_f3, MMA_SILVER, FLAG_DOUBLE_SIDED | FLAG_SPECULAR)
    m.add_line(p_f0, p_f1, MMA_FRAME)
    m.add_line(p_f1, p_f2, MMA_FRAME)
    m.add_line(p_f2, p_f3, MMA_FRAME)
    m.add_line(p_f3, p_f0, MMA_FRAME)

    # Left & right angled side panels
    p_l0 = m.add_vert(-0.13, -0.16,  0.12)
    p_l1 = m.add_vert(-0.13, -0.16, -0.12)
    p_l2 = m.add_vert(-0.07, -0.36, -0.06)
    p_l3 = m.add_vert(-0.07, -0.36,  0.04)
    m.add_quad(p_l0, p_l1, p_l2, p_l3, MMA_SILVER, FLAG_DOUBLE_SIDED | FLAG_SPECULAR)
    m.add_line(p_l0, p_l1, MMA_FRAME)
    m.add_line(p_l1, p_l2, MMA_FRAME)

    p_r0 = m.add_vert( 0.13, -0.16,  0.12)
    p_r1 = m.add_vert( 0.13, -0.16, -0.12)
    p_r2 = m.add_vert( 0.07, -0.36, -0.06)
    p_r3 = m.add_vert( 0.07, -0.36,  0.04)
    m.add_quad(p_r1, p_r0, p_r3, p_r2, MMA_SILVER, FLAG_DOUBLE_SIDED | FLAG_SPECULAR)
    m.add_line(p_r0, p_r1, MMA_FRAME)
    m.add_line(p_r1, p_r2, MMA_FRAME)

    # 3. Dual Deployable Solar Array Wings along +/- X
    # Each wing has an inner yoke/boom and dual solar panel segments
    m.add_line_pts(-0.14, 0.08, 0.0, -0.92, 0.08, 0.0, BUS_SILVER)
    m.add_panel_xz(-0.56, 0.08, 0.0, 0.64, 0.22, SOLAR_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOLAR_EDGE)

    m.add_line_pts( 0.14, 0.08, 0.0,  0.92, 0.08, 0.0, BUS_SILVER)
    m.add_panel_xz( 0.56, 0.08, 0.0, 0.64, 0.22, SOLAR_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOLAR_EDGE)

    # 4. Intersatellite Crosslink (ISL) radome dishes on top corners
    m.add_box(-0.11, 0.28, 0.0, 0.06, 0.06, 0.06, BUS_SILVER)
    m.add_box( 0.11, 0.28, 0.0, 0.06, 0.06, 0.06, BUS_SILVER)

    return m


def build_envisat():
    # Envisat (ESA European Environmental Satellite - Largest civilian Earth observation satellite & derelict debris)
    # Distinctive architecture:
    # 1. Enormous 10m x 4m rectangular spacecraft body (box bus) along Z.
    # 2. Highly asymmetric HUGE single-wing solar array on -X side (14m x 4.5m total in real life).
    # 3. Side-mounted long Advanced Synthetic Aperture Radar (ASAR) antenna panel along one flank (+X / +Y).
    # 4. Ka-band DRS data relay antenna boom pointing zenith (+Y / +Z).
    m = MeshBuilder("MODEL_ENVISAT")
    BUS_WHITE   = (242, 246, 252)
    BUS_DARK    = (65, 72, 85)
    RADAR_WHITE = (235, 238, 245)
    RADAR_EDGE  = (175, 185, 200)
    SOLAR_BLUE  = (38, 92, 200)
    SOLAR_EDGE  = (150, 185, 235)
    BOOM_SILVER = (195, 205, 218)
    GOLD_MLI    = (230, 175, 45)

    # 1. Long Rectangular Main Body along Z (z from -0.45 to +0.45, w=0.24, h=0.26)
    m.add_box(0.0, 0.0, 0.0, 0.24, 0.26, 0.82, BUS_WHITE)
    # Service module / engine section at aft (-Z)
    m.add_box(0.0, 0.0, -0.44, 0.22, 0.24, 0.10, BUS_DARK)
    m.add_box(0.0, -0.06, 0.20, 0.25, 0.16, 0.22, GOLD_MLI) # MERIS / AATSR payload package

    # 2. Asymmetric Single Solar Wing on -X side (extremely long, iconic single-wing layout)
    # Mast extending from -X side out to -1.02
    m.add_line_pts(-0.12, 0.06, 0.0, -1.02, 0.06, 0.0, BOOM_SILVER)
    # Wide 4-section solar array on -X
    m.add_panel_xz(-0.62, 0.06, 0.0, 0.74, 0.36, SOLAR_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOLAR_EDGE)
    # Secondary trailing wing strip
    m.add_panel_xz(-0.62, 0.06, 0.24, 0.70, 0.10, SOLAR_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOLAR_EDGE)

    # 3. ASAR (Advanced Synthetic Aperture Radar) Antenna
    # Massive rectangular radar plate mounted on +X side along the entire fuselage
    m.add_box(0.14, 0.02, 0.0, 0.03, 0.18, 0.76, RADAR_WHITE)
    m.add_line_pts(0.155, -0.07, -0.38, 0.155, -0.07, 0.38, RADAR_EDGE)
    m.add_line_pts(0.155,  0.11, -0.38, 0.155,  0.11, 0.38, RADAR_EDGE)
    m.add_line_pts(0.155, -0.07, 0.0,   0.155,  0.11, 0.0,   RADAR_EDGE)

    # 4. DRS Data Relay Antenna (steerable mast + dish pointing up/back)
    m.add_line_pts(0.0, 0.13, 0.32, 0.0, 0.36, 0.40, BOOM_SILVER)
    m.add_cone_y(0.0, 0.36, 0.40, 0.10, 0.05, 6, BUS_WHITE, FLAG_DOUBLE_SIDED)

    return m


def build_herschel():
    # Herschel Space Observatory (ESA Far-Infrared Flagship)
    # Distinctive architecture:
    # 1. Giant thermos / Dewar cryostat barrel along Z with prominent angled sunshade baffle.
    # 2. Large curved sunshield behind the telescope (-Y / +Z) shielding from Sun and Earth.
    #    Covered with solar cells on the back side.
    # 3. Large parabolic primary mirror exposed inside the open telescope cavity.
    # 4. Hexagonal Service Module (SVM) base underneath the cryostat.
    m = MeshBuilder("MODEL_HERSCHEL")
    DEWAR_SILVER = (220, 228, 240)
    SHIELD_GOLD  = (238, 185, 48)  # Golden multi-layer insulation on front
    SHIELD_SOLAR = (45, 95, 205)   # Solar array on backside
    SHIELD_EDGE  = (175, 140, 35)
    MIRROR_GOLD  = (250, 200, 40)
    DARK_INT     = (28, 32, 42)
    SVM_DARK     = (65, 72, 85)

    # 1. Main Cryostat / Telescope Barrel along Z (centered at z=0.04, radius 0.22, length 0.54)
    m.add_cylinder_z(0.0, 0.0, 0.04, 0.22, 0.54, 8, DEWAR_SILVER)
    # Dark cavity inside front aperture (+Z at z=0.31)
    m.add_panel_xy(0.0, 0.0, 0.31, 0.28, 0.28, DARK_INT, 0)
    # Iconic 3.5m Silicon Carbide primary mirror inside facing +Z
    m.add_cylinder_z(0.0, 0.0, 0.15, 0.16, 0.04, 6, MIRROR_GOLD)

    # 2. Huge Curved Sunshield / Solar Array on -Y side (backing the entire cryostat)
    # Front facing cryostat (+Y) is gold thermal blanket, rear facing sun (-Y) is solar cells
    # Center back shield
    m.add_panel_xz(0.0, -0.25, 0.06, 0.42, 0.74, SHIELD_GOLD, FLAG_DOUBLE_SIDED)
    m.add_panel_xz(0.0, -0.255, 0.06, 0.42, 0.74, SHIELD_SOLAR, FLAG_DOUBLE_SIDED | FLAG_SPECULAR)
    m.add_line_pts(-0.21, -0.25, -0.31,  0.21, -0.25, -0.31, SHIELD_EDGE)
    m.add_line_pts(-0.21, -0.25,  0.43,  0.21, -0.25,  0.43, SHIELD_EDGE)
    m.add_line_pts(-0.21, -0.25, -0.31, -0.21, -0.25,  0.43, SHIELD_EDGE)
    m.add_line_pts( 0.21, -0.25, -0.31,  0.21, -0.25,  0.43, SHIELD_EDGE)

    # Wing flaps on sunshield wrapping around barrel
    v_fl0 = m.add_vert(-0.21, -0.25, -0.28)
    v_fl1 = m.add_vert(-0.21, -0.25,  0.42)
    v_fl2 = m.add_vert(-0.36, -0.10,  0.42)
    v_fl3 = m.add_vert(-0.36, -0.10, -0.28)
    m.add_quad(v_fl0, v_fl1, v_fl2, v_fl3, SHIELD_GOLD, FLAG_DOUBLE_SIDED)

    v_fr0 = m.add_vert( 0.21, -0.25, -0.28)
    v_fr1 = m.add_vert( 0.21, -0.25,  0.42)
    v_fr2 = m.add_vert( 0.36, -0.10,  0.42)
    v_fr3 = m.add_vert( 0.36, -0.10, -0.28)
    m.add_quad(v_fr1, v_fr0, v_fr3, v_fr2, SHIELD_GOLD, FLAG_DOUBLE_SIDED)

    # 3. Angled Top Aperture Sunshade (+Z front rim angled forward toward sunshield)
    v_top_l = m.add_vert(-0.18, -0.25, 0.54)
    v_top_r = m.add_vert( 0.18, -0.25, 0.54)
    v_fwd_r = m.add_vert( 0.18,  0.18, 0.31)
    v_fwd_l = m.add_vert(-0.18,  0.18, 0.31)
    m.add_line(v_top_l, v_top_r, SHIELD_EDGE)
    m.add_line(v_top_r, v_fwd_r, DEWAR_SILVER)
    m.add_line(v_fwd_r, v_fwd_l, DEWAR_SILVER)
    m.add_line(v_fwd_l, v_top_l, DEWAR_SILVER)

    # 4. Service Module (SVM) - Octagonal bus at base (-Z at z=-0.36, radius 0.26, length 0.18)
    m.add_cylinder_z(0.0, 0.0, -0.34, 0.26, 0.18, 8, SVM_DARK)

    return m


def build_sentinel1():
    # Sentinel-1C / Sentinel-1 Radar Earth Observation Satellite (ESA Copernicus)
    # Distinctive architecture:
    # 1. 12-meter deployable C-band Synthetic Aperture Radar (SAR) long planar antenna:
    #    Mounted along the X axis, forming a giant slender blade / ruler (length ~1.60 in model scale).
    # 2. Dual deployable solar array wings extending along +/- Z (perpendicular to radar antenna!).
    #    Forms an iconic 3D cross configuration.
    # 3. Main prismatic avionics & propulsion bus at center.
    # 4. Nadir optical earth sensors and X-band downlink antennas.
    m = MeshBuilder("MODEL_SENTINEL1")
    BUS_WHITE   = (242, 246, 252)
    BUS_DARK    = (60, 68, 78)
    RADAR_GOLD  = (235, 185, 45)  # Gold/copper slotted waveguide SAR face
    RADAR_FRAME = (165, 130, 30)
    RADAR_BACK  = (70, 78, 88)
    SOLAR_BLUE  = (38, 92, 205)
    SOLAR_EDGE  = (150, 185, 235)
    BOOM_SILVER = (195, 205, 218)

    # 1. Central Spacecraft Bus (box along Y/Z, centered at x=0, y=0.06, z=0.0)
    m.add_box(0.0, 0.06, 0.0, 0.24, 0.26, 0.52, BUS_WHITE)
    m.add_box(0.0, 0.06, -0.28, 0.20, 0.22, 0.08, BUS_DARK) # Propulsion module

    # 2. The Iconic 12-meter C-SAR Antenna Blade (long planar array along X)
    # Antenna panel mounted on nadir face (-Y side at y = -0.10)
    # Total span X: from -0.86 to +0.86 (width 1.72), chord Z: 0.16
    # Active phased array face pointing down (-Y)
    m.add_panel_xz(0.0, -0.10, 0.0, 1.72, 0.16, RADAR_GOLD, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, RADAR_FRAME)
    # Structural backing on top side
    m.add_panel_xz(0.0, -0.075, 0.0, 1.70, 0.14, RADAR_BACK, 0)
    # Five distinct radar panel segments separated by hinge lines
    for sx in (-0.51, -0.17, 0.17, 0.51):
        m.add_line_pts(sx, -0.10, -0.08, sx, -0.10, 0.08, RADAR_FRAME)
    # Stiffening support truss connecting bus to radar wings
    m.add_line_pts(-0.12, -0.04, 0.0, -0.45, -0.08, 0.0, BOOM_SILVER)
    m.add_line_pts( 0.12, -0.04, 0.0,  0.45, -0.08, 0.0, BOOM_SILVER)

    # 3. Dual Deployable Solar Array Wings along +/- Z (Perpendicular to Radar!)
    # Front wing (+Z)
    m.add_line_pts(0.0, 0.12, 0.26, 0.0, 0.12, 0.88, BOOM_SILVER)
    m.add_panel_xy(0.0, 0.12, 0.58, 0.38, 0.60, SOLAR_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOLAR_EDGE)
    # Aft wing (-Z)
    m.add_line_pts(0.0, 0.12, -0.26, 0.0, 0.12, -0.88, BOOM_SILVER)
    m.add_panel_xy(0.0, 0.12, -0.58, 0.38, 0.60, SOLAR_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOLAR_EDGE)

    return m


def build_fengyun4():
    # Fengyun-4A / 4B (China New-Gen Geostationary Meteorological Satellite)
    # Distinctive architecture:
    # 1. Asymmetric single-wing solar array on -X side (SAAB - Solar Array Drive Mechanism).
    # 2. Long slender cone/boom on +X side: Solar Sail / Counterweight Boom (balancing solar radiation torque!).
    # 3. Large optical instrument hood on nadir face (+Z): AGRI Advanced Geosynchronous Radiation Imager
    #    and GIIRS Interferometric Atmospheric Sounder.
    # 4. Rectangular GEO communications and telemetry antenna dishes.
    m = MeshBuilder("MODEL_FENGYUN4")
    BUS_GOLD    = (238, 185, 45)  # Gold MLI thermal foil covering main body
    BUS_FRAME   = (165, 125, 25)
    HOOD_WHITE  = (242, 246, 252) # White thermal radiators & instrument baffle
    DARK_OPTIC  = (30, 35, 45)    # Sensor aperture
    SOLAR_BLUE  = (38, 95, 210)
    SOLAR_EDGE  = (150, 185, 235)
    BOOM_SILVER = (200, 210, 225)
    SAIL_SILVER = (215, 225, 238)

    # 1. Main Spacecraft Body (Cube wrapped in golden Kapton MLI)
    m.add_box(0.0, 0.0, 0.0, 0.38, 0.38, 0.38, BUS_GOLD)

    # 2. Asymmetric Single Solar Wing on -X side
    # Main solar mast extending to -0.98
    m.add_line_pts(-0.19, 0.0, 0.0, -0.98, 0.0, 0.0, BOOM_SILVER)
    # Large 3-panel solar array (span 0.68, chord Y 0.44)
    m.add_panel_xy(-0.62, 0.0, 0.0, 0.68, 0.44, SOLAR_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOLAR_EDGE)

    # 3. Iconic Solar Radiation Balance Boom on opposite (+X) side
    # Long slender boom with triangular/conical sail at tip
    m.add_line_pts(0.19, 0.0, 0.0, 0.88, 0.0, 0.0, BOOM_SILVER)
    # Triangular solar sail at boom tip
    v_tip = m.add_vert(0.96, 0.0, 0.0)
    v_s0  = m.add_vert(0.82, 0.16, 0.0)
    v_s1  = m.add_vert(0.82, -0.16, 0.0)
    m.add_tri(v_tip, v_s0, v_s1, SAIL_SILVER, FLAG_DOUBLE_SIDED)
    m.add_line(v_tip, v_s0, BOOM_SILVER)
    m.add_line(v_s0, v_s1, BOOM_SILVER)
    m.add_line(v_s1, v_tip, BOOM_SILVER)

    # 4. Large Optical Imager Hood (AGRI) on earth-facing face (+Z)
    m.add_box(0.05, 0.06, 0.25, 0.22, 0.22, 0.16, HOOD_WHITE)
    m.add_panel_xy(0.05, 0.06, 0.335, 0.16, 0.16, DARK_OPTIC, 0) # Aperture

    # Ka-band and telemetry antenna dishes
    m.add_cone_y(-0.06, 0.24, -0.06, 0.10, 0.05, 6, HOOD_WHITE, FLAG_DOUBLE_SIDED)

    return m


def build_swift():
    # Swift / Neil Gehrels Swift Observatory (NASA Gamma-Ray Burst Explorer)
    # Distinctive architecture:
    # 1. Iconic BAT (Burst Alert Telescope) D-shaped / wide rectangular coded-aperture mask:
    #    A prominent broad forward-facing deck with a large lead honeycomb grid.
    # 2. Co-aligned XRT (X-ray Telescope) and UVOT (UV/Optical Telescope) cylindrical barrels.
    # 3. Dual fixed solar array wings angled backwards (+/- X).
    # 4. Octagonal spacecraft bus and star trackers.
    m = MeshBuilder("MODEL_SWIFT")
    BAT_LEAD    = (145, 155, 170) # Coded aperture mask deck
    BAT_FRAME   = (90, 100, 115)
    BAT_HOOD    = (238, 185, 45)  # Gold MLI tent around detector plane
    XRT_SILVER  = (215, 225, 238) # XRT/UVOT telescope tubes
    BUS_DARK    = (60, 68, 80)
    SOLAR_BLUE  = (40, 95, 210)
    SOLAR_EDGE  = (150, 185, 235)
    BOOM_SILVER = (190, 200, 215)

    # 1. Spacecraft Bus (octagonal lower module along Z, centered at z=-0.22)
    m.add_cylinder_z(0.0, 0.0, -0.24, 0.22, 0.22, 8, BUS_DARK)

    # 2. BAT (Burst Alert Telescope) Large Coded Aperture Mask & Truncated Pyramid Tent
    # Golden MLI pyramid tent expanding forward from bus (z=-0.13 to z=+0.16)
    v_b0 = m.add_vert(-0.16, -0.16, -0.13)
    v_b1 = m.add_vert( 0.16, -0.16, -0.13)
    v_b2 = m.add_vert( 0.16,  0.16, -0.13)
    v_b3 = m.add_vert(-0.16,  0.16, -0.13)

    v_t0 = m.add_vert(-0.28, -0.22,  0.18)
    v_t1 = m.add_vert( 0.28, -0.22,  0.18)
    v_t2 = m.add_vert( 0.28,  0.22,  0.18)
    v_t3 = m.add_vert(-0.28,  0.22,  0.18)

    m.add_quad(v_b0, v_b1, v_t1, v_t0, BAT_HOOD)
    m.add_quad(v_b1, v_b2, v_t2, v_t1, BAT_HOOD)
    m.add_quad(v_b2, v_b3, v_t3, v_t2, BAT_HOOD)
    m.add_quad(v_b3, v_b0, v_t0, v_t3, BAT_HOOD)

    # Large flat BAT coded aperture mask on top of pyramid (+Z at z=0.185)
    m.add_panel_xy(0.0, 0.0, 0.185, 0.54, 0.42, BAT_LEAD, FLAG_DOUBLE_SIDED, BAT_FRAME)
    # Honeycomb grid dividing lines
    m.add_line_pts(-0.27, 0.0, 0.186, 0.27, 0.0, 0.186, BAT_FRAME)
    m.add_line_pts(0.0, -0.21, 0.186, 0.0, 0.21, 0.186, BAT_FRAME)

    # 3. Co-aligned XRT (X-ray Telescope) long tube extending alongside BAT
    m.add_cylinder_z(0.12, 0.10, 0.10, 0.07, 0.52, 6, XRT_SILVER)
    # UVOT optical tube
    m.add_cylinder_z(-0.12, 0.10, 0.04, 0.05, 0.38, 6, XRT_SILVER)

    # 4. Dual Deployable Solar Array Wings along +/- X
    m.add_line_pts(-0.22, 0.0, -0.24, -0.84, 0.0, -0.24, BOOM_SILVER)
    m.add_panel_xz(-0.54, 0.0, -0.24, 0.58, 0.26, SOLAR_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOLAR_EDGE)

    m.add_line_pts( 0.22, 0.0, -0.24,  0.84, 0.0, -0.24, BOOM_SILVER)
    m.add_panel_xz( 0.54, 0.0, -0.24, 0.58, 0.26, SOLAR_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOLAR_EDGE)

    return m


def build_hera():
    # HERA (ESA Planetary Defense & Asteroid Mission to Didymos/Dimorphos)
    # Distinctive architecture:
    # 1. Cube-shaped deep space bus wrapped in white/silver thermal blankets.
    # 2. Prominent 1.13-meter High Gain Antenna (HGA) carbon-fiber parabolic dish mounted on top/front.
    # 3. Dual deployable carbon-fiber solar arrays along +/- X.
    # 4. Deep space instruments: AFC framing cameras, TIRI thermal infrared imager, and CubeSat deployers.
    m = MeshBuilder("MODEL_HERA")
    BUS_WHITE   = (244, 248, 252)
    DISH_WHITE  = (232, 238, 248) # Carbon-fiber white dish
    DISH_RIM    = (150, 160, 180)
    FEED_DARK   = (45, 50, 60)
    SOLAR_BLUE  = (32, 85, 195)
    SOLAR_EDGE  = (140, 175, 230)
    BOOM_SILVER = (195, 205, 220)
    GOLD_MLI    = (235, 180, 48)

    # 1. Main Cube Bus (w=0.36, h=0.36, d=0.34 centered at origin)
    m.add_box(0.0, 0.0, 0.0, 0.36, 0.36, 0.34, BUS_WHITE)
    m.add_box(0.0, 0.0, -0.175, 0.28, 0.28, 0.03, GOLD_MLI) # Aft propulsion shield

    # 2. Prominent 1.13m High Gain Antenna (HGA) dish mounted on +Z face
    # Parabolic dish base at z=0.18, dish center at z=0.28, radius=0.24
    m.add_cone_y(0.0, 0.06, 0.24, 0.22, 0.08, 10, DISH_WHITE, FLAG_DOUBLE_SIDED)
    # Dish rim highlight
    for i in range(10):
        a0 = 2.0 * math.pi * i / 10
        a1 = 2.0 * math.pi * (i + 1) / 10
        m.add_line_pts(0.22 * math.cos(a0), 0.06 + 0.08, 0.24 + 0.22 * math.sin(a0),
                       0.22 * math.cos(a1), 0.06 + 0.08, 0.24 + 0.22 * math.sin(a1), DISH_RIM)
    # Subreflector / feed horn tripod
    m.add_line_pts(0.0, 0.06, 0.24, 0.0, 0.24, 0.24, FEED_DARK)
    m.add_box(0.0, 0.24, 0.24, 0.04, 0.04, 0.04, FEED_DARK)

    # 3. Dual Deployable Deep-Space Solar Wings along +/- X
    # Each wing has 3 panels with carbon-fiber dark backing
    m.add_line_pts(-0.18, 0.0, 0.0, -0.88, 0.0, 0.0, BOOM_SILVER)
    m.add_panel_xz(-0.54, 0.0, 0.0, 0.66, 0.24, SOLAR_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOLAR_EDGE)

    m.add_line_pts( 0.18, 0.0, 0.0,  0.88, 0.0, 0.0, BOOM_SILVER)
    m.add_panel_xz( 0.54, 0.0, 0.0, 0.66, 0.24, SOLAR_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOLAR_EDGE)

    # 4. Asteroid Framing Cameras & CubeSat ejection pods (Juventas & Milani)
    m.add_box(0.12, -0.14, 0.18, 0.08, 0.08, 0.06, FEED_DARK)
    m.add_box(-0.12, -0.14, 0.18, 0.08, 0.08, 0.06, FEED_DARK)

    return m


def build_jwst():
    # James Webb Space Telescope: 5-layer kite sunshield + 18-seg golden hexagonal primary mirror + tripod
    m = MeshBuilder("MODEL_JWST")
    SHIELD_TOP = (210, 218, 232)
    SHIELD_BTM = (195, 165, 205)
    SHIELD_EDGE= (145, 155, 175)
    GOLD_MIR   = (250, 195, 35)
    GOLD_EDGE  = (180, 130, 20)
    DARK_STRUT = (55, 62, 72)

    # 3 stacked kite-shaped sunshield layers (representative of 5-layer Kapton shield)
    for idx, (y_off, sc, col) in enumerate([(0.0, 1.0, SHIELD_TOP), (-0.06, 1.04, SHIELD_BTM), (-0.12, 1.08, SHIELD_BTM)]):
        vf = m.add_vert(0.0, y_off,  0.88 * sc)
        vr = m.add_vert(0.56 * sc, y_off,  0.08 * sc)
        vb = m.add_vert(0.0, y_off, -0.74 * sc)
        vl = m.add_vert(-0.56 * sc, y_off, 0.08 * sc)
        m.add_tri(vf, vr, vb, col, FLAG_DOUBLE_SIDED)
        m.add_tri(vf, vb, vl, col, FLAG_DOUBLE_SIDED)
        if idx == 0:
            m.add_line(vf, vr, SHIELD_EDGE)
            m.add_line(vr, vb, SHIELD_EDGE)
            m.add_line(vb, vl, SHIELD_EDGE)
            m.add_line(vl, vf, SHIELD_EDGE)

    # Iconic golden hexagonal primary mirror standing on top (+Y, facing +Z)
    m_verts = []
    for i in range(6):
        a = math.pi / 6.0 + i * math.pi / 3.0
        px = 0.34 * math.cos(a)
        py = 0.42 + 0.34 * math.sin(a)
        m_verts.append(m.add_vert(px, py, -0.05))
    mc = m.add_vert(0.0, 0.42, -0.03)
    for i in range(6):
        ni = (i + 1) % 6
        m.add_tri(mc, m_verts[i], m_verts[ni], GOLD_MIR, FLAG_DOUBLE_SIDED | FLAG_SPECULAR)
        m.add_line(m_verts[i], m_verts[ni], GOLD_EDGE)
    # Inner dark baffle core & secondary mirror tripod
    m.add_box(0.0, 0.42, 0.01, 0.10, 0.10, 0.06, DARK_STRUT)
    sec_v = m.add_vert(0.0, 0.42, 0.48)
    m.add_line(m_verts[1], sec_v, DARK_STRUT)
    m.add_line(m_verts[3], sec_v, DARK_STRUT)
    m.add_line(m_verts[5], sec_v, DARK_STRUT)
    m.add_box(0.0, 0.42, 0.48, 0.07, 0.07, 0.04, GOLD_MIR)
    return m


def build_deepspace():
    # Voyager-style Deep Space Probe: large white HGA dish, octagonal bus, long magnetometer boom, RTG boom
    m = MeshBuilder("MODEL_DEEPSPACE")
    WHITE   = (244, 246, 250)
    SILVER  = (185, 195, 210)
    DARK    = (65, 72, 85)
    GOLD    = (220, 175, 55)

    # Central decagonal/octagonal bus
    m.add_cylinder_y(0.0, -0.05, 0.0, 0.22, 0.18, 8, DARK)
    # High-gain parabolic dish on top (+Y)
    m.add_cone_y(0.0, 0.22, 0.0, 0.48, -0.15, 10, WHITE, FLAG_DOUBLE_SIDED)
    # Tripod feed horn
    feed = m.add_vert(0.0, 0.48, 0.0)
    for a_deg in (0, 120, 240):
        ar = math.radians(a_deg)
        base = m.add_vert(0.32 * math.cos(ar), 0.16, 0.32 * math.sin(ar))
        m.add_line(base, feed, SILVER)
    m.add_box(0.0, 0.48, 0.0, 0.06, 0.06, 0.06, GOLD)

    # Long Magnetometer Boom (+X)
    m.add_line_pts(0.20, -0.05, 0.0, 1.05, -0.05, 0.0, SILVER)
    m.add_line_pts(0.20, -0.09, 0.03, 1.05, -0.05, 0.0, SILVER)
    # RTG Power Boom (-X)
    m.add_cylinder_x(-0.52, -0.08, 0.0, 0.06, 0.44, 4, DARK)
    # Science Scan Platform (+Z)
    m.add_line_pts(0.0, -0.05, 0.20, 0.0, -0.05, 0.56, SILVER)
    m.add_box(0.0, -0.05, 0.60, 0.12, 0.10, 0.12, GOLD)
    return m


def build_rocket():
    # Rocket Upper Stage / Booster Body (R/B): white/orange cylinder, dark interstage band, engine bell
    m = MeshBuilder("MODEL_ROCKET")
    WHITE  = (242, 245, 250)
    ORANGE = (240, 130, 45)
    DARK   = (58, 64, 75)
    SILVER = (175, 185, 198)

    m.add_cylinder_y(0.0, 0.05, 0.0, 0.19, 0.72, 8, WHITE)
    m.add_cylinder_y(0.0, 0.46, 0.0, 0.19, 0.10, 8, DARK)
    m.add_cone_y(0.0, 0.51, 0.0, 0.19, 0.32, 8, ORANGE)
    # Engine thrust structure & nozzle bell at bottom
    m.add_cylinder_y(0.0, -0.35, 0.0, 0.14, 0.10, 8, DARK)
    m.add_cone_y(0.0, -0.62, 0.0, 0.15, 0.24, 8, SILVER, FLAG_DOUBLE_SIDED)
    return m


def build_dfh1():
    # Dong Fang Hong-1 (72-hedron spherical satellite + waist ring + 4 long whip antennas)
    m = MeshBuilder("MODEL_DFH1")
    SILVER = (225, 232, 242)
    WHITE  = (248, 250, 255)
    GOLD   = (240, 195, 75)

    # Octahedral/geodesic sphere approximation (clean faceted look)
    r = 0.34
    rings = [(-0.78, 0.22), (0.0, 0.34), (0.78, 0.22)]
    ring_verts = []
    segs = 8
    for y_f, rad in rings:
        rv = []
        for i in range(segs):
            a = 2.0 * math.pi * i / segs
            rv.append(m.add_vert(rad * math.cos(a), r * y_f, rad * math.sin(a)))
        ring_verts.append(rv)
    top_v = m.add_vert(0.0, r * 1.02, 0.0)
    bot_v = m.add_vert(0.0, -r * 1.02, 0.0)
    for i in range(segs):
        ni = (i + 1) % segs
        m.add_tri(top_v, ring_verts[2][ni], ring_verts[2][i], WHITE)
        m.add_quad(ring_verts[1][i], ring_verts[1][ni], ring_verts[2][ni], ring_verts[2][i], SILVER)
        m.add_quad(ring_verts[0][i], ring_verts[0][ni], ring_verts[1][ni], ring_verts[1][i], SILVER)
        m.add_tri(bot_v, ring_verts[0][i], ring_verts[0][ni], WHITE)

    # Equatorial gold band & 4 iconic long whip antennas
    m.add_cylinder_y(0.0, 0.0, 0.0, 0.36, 0.05, 8, GOLD)
    for a_deg in (45, 135, 225, 315):
        ar = math.radians(a_deg)
        x0, z0 = 0.26 * math.cos(ar), 0.26 * math.sin(ar)
        x1, z1 = 0.96 * math.cos(ar), 0.96 * math.sin(ar)
        m.add_line_pts(x0, 0.14, z0, x1, 0.62, z1, WHITE)
    return m


def build_bluewalker3():
    # BlueWalker 3: Huge 64m^2 flat phased-array square blanket + central bus
    m = MeshBuilder("MODEL_BLUEWALKER3")
    ARRAY_BLUE = (42, 88, 175)
    ARRAY_DARK = (28, 58, 122)
    SILVER     = (210, 218, 228)
    GOLD       = (230, 180, 60)

    # Giant square phased array in XZ plane
    m.add_panel_xz(0.0, 0.0, 0.0, 1.56, 1.56, ARRAY_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SILVER)
    # Grid ribs across the array
    for off in (-0.39, 0.0, 0.39):
        m.add_line_pts(off, 0.01, -0.78, off, 0.01, 0.78, ARRAY_DARK)
        m.add_line_pts(-0.78, 0.01, off, 0.78, 0.01, off, ARRAY_DARK)
    # Small central hub / deployment mast on top
    m.add_box(0.0, 0.06, 0.0, 0.22, 0.10, 0.22, GOLD)
    return m


def build_weather():
    # Weather Satellite (NOAA / Fengyun-3): rectangular bus, 1 large solar wing, nadir instrument cluster
    m = MeshBuilder("MODEL_WEATHER")
    WHITE    = (240, 244, 250)
    GOLD     = (228, 178, 52)
    SOL_BLUE = (58, 118, 210)
    SOL_EDGE = (165, 195, 238)
    DARK     = (65, 72, 85)

    m.add_box(0.0, 0.0, 0.0, 0.38, 0.32, 0.56, WHITE)
    m.add_box(0.0, -0.18, 0.12, 0.28, 0.08, 0.28, GOLD)
    m.add_cylinder_y(0.0, -0.25, -0.10, 0.10, 0.12, 6, DARK) # Optical radiometer lens
    # Single large cantilevered solar array (+X) + small counterweight boom (-X)
    m.add_line_pts(0.18, 0.0, 0.0, 1.05, 0.0, 0.0, WHITE)
    m.add_panel_xz(0.68, 0.0, 0.0, 0.74, 0.36, SOL_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOL_EDGE)
    m.add_line_pts(-0.18, 0.05, 0.0, -0.45, 0.12, 0.0, WHITE)
    return m


def build_navigation():
    # Navigation Satellite (GPS / BeiDou / Galileo): gold hexagonal bus + dual solar wings + L-band array
    m = MeshBuilder("MODEL_NAVIGATION")
    GOLD     = (238, 185, 48)
    SILVER   = (205, 214, 226)
    SOL_BLUE = (52, 102, 195)
    SOL_EDGE = (160, 190, 235)

    m.add_cylinder_y(0.0, 0.0, 0.0, 0.24, 0.30, 6, GOLD)
    # Earth-facing L-band helix antenna plate (-Y)
    m.add_panel_xz(0.0, -0.18, 0.0, 0.28, 0.28, SILVER, FLAG_DOUBLE_SIDED)
    m.add_line_pts(0.0, -0.18, 0.0, 0.0, -0.34, 0.0, GOLD)
    # Symmetric dual solar wings
    m.add_line_pts(-0.98, 0.0, 0.0, 0.98, 0.0, 0.0, SILVER)
    m.add_panel_xz(-0.62, 0.0, 0.0, 0.68, 0.28, SOL_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOL_EDGE)
    m.add_panel_xz( 0.62, 0.0, 0.0, 0.68, 0.28, SOL_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOL_EDGE)
    return m


def build_communication():
    # Communication / Starlink-style flat-panel satellite
    m = MeshBuilder("MODEL_COMMUNICATION")
    SILVER   = (215, 222, 232)
    DARK_BUS = (72, 82, 98)
    SOL_BLUE = (65, 130, 220)
    SOL_EDGE = (170, 200, 240)

    # Flat chassis
    m.add_box(0.0, -0.05, 0.0, 0.42, 0.08, 0.60, DARK_BUS)
    m.add_panel_xz(0.0, -0.10, 0.16, 0.26, 0.22, SILVER, FLAG_DOUBLE_SIDED)
    # Single tall vertical/angled shark-fin solar wing (+Y)
    m.add_panel_xy(0.0, 0.44, 0.0, 0.38, 0.86, SOL_BLUE, FLAG_DOUBLE_SIDED | FLAG_SPECULAR, SOL_EDGE)
    return m


def build_debris():
    # Space Debris: irregular torn metallic shard & bent truss fragment
    m = MeshBuilder("MODEL_DEBRIS")
    METAL_L = (180, 188, 198)
    METAL_D = (115, 122, 135)
    RUST    = (185, 130, 85)

    v0 = m.add_vert(-0.45, -0.12, -0.25)
    v1 = m.add_vert( 0.35, -0.22, -0.15)
    v2 = m.add_vert( 0.52,  0.18,  0.10)
    v3 = m.add_vert(-0.15,  0.34,  0.22)
    v4 = m.add_vert(-0.32,  0.08,  0.42)
    v5 = m.add_vert( 0.12, -0.08, -0.45)
    m.add_tri(v0, v1, v2, METAL_L, FLAG_DOUBLE_SIDED)
    m.add_tri(v0, v2, v3, METAL_D, FLAG_DOUBLE_SIDED)
    m.add_tri(v0, v3, v4, METAL_L, FLAG_DOUBLE_SIDED)
    m.add_tri(v1, v5, v2, RUST, FLAG_DOUBLE_SIDED)
    m.add_tri(v2, v4, v3, METAL_D, FLAG_DOUBLE_SIDED)
    m.add_line(v0, v5, METAL_L)
    m.add_line(v2, v4, RUST)
    return m


def build_spaceplane():
    # X-37B Orbital Spaceplane: white upper fuselage, black thermal tile belly, delta wings, V-tail
    m = MeshBuilder("MODEL_SPACEPLANE")
    WHITE = (242, 245, 250)
    BLACK = (45, 50, 58)
    GRAY  = (140, 148, 160)

    # Fuselage body along Z (nose at +0.65, tail at -0.55)
    m.add_box(0.0, 0.04, 0.0, 0.18, 0.12, 0.85, WHITE)
    m.add_box(0.0, -0.03, 0.0, 0.20, 0.05, 0.85, BLACK)
    # Pointed nose cone
    n_tip = m.add_vert(0.0, 0.0, 0.72)
    n_tl  = m.add_vert(-0.09, 0.08, 0.42)
    n_tr  = m.add_vert( 0.09, 0.08, 0.42)
    n_bl  = m.add_vert(-0.09,-0.04, 0.42)
    n_br  = m.add_vert( 0.09,-0.04, 0.42)
    m.add_tri(n_tip, n_tl, n_tr, WHITE)
    m.add_tri(n_tip, n_br, n_bl, BLACK)
    m.add_tri(n_tip, n_bl, n_tl, WHITE)
    m.add_tri(n_tip, n_tr, n_br, WHITE)

    # Swept Delta Wings
    wl_f = m.add_vert(-0.09, -0.02,  0.34)
    wl_r = m.add_vert(-0.09, -0.02, -0.42)
    wl_t = m.add_vert(-0.62, -0.02, -0.42)
    m.add_tri(wl_f, wl_t, wl_r, WHITE, FLAG_DOUBLE_SIDED)
    m.add_line(wl_f, wl_t, BLACK)

    wr_f = m.add_vert( 0.09, -0.02,  0.34)
    wr_r = m.add_vert( 0.09, -0.02, -0.42)
    wr_t = m.add_vert( 0.62, -0.02, -0.42)
    m.add_tri(wr_f, wr_r, wr_t, WHITE, FLAG_DOUBLE_SIDED)
    m.add_line(wr_f, wr_t, BLACK)

    # Cantilevered V-Tail fins
    tl_b = m.add_vert(-0.06, 0.08, -0.26)
    tl_r = m.add_vert(-0.06, 0.08, -0.44)
    tl_u = m.add_vert(-0.18, 0.28, -0.46)
    m.add_tri(tl_b, tl_u, tl_r, GRAY, FLAG_DOUBLE_SIDED)

    tr_b = m.add_vert( 0.06, 0.08, -0.26)
    tr_r = m.add_vert( 0.06, 0.08, -0.44)
    tr_u = m.add_vert( 0.18, 0.28, -0.46)
    m.add_tri(tr_b, tr_r, tr_u, GRAY, FLAG_DOUBLE_SIDED)
    return m


def build_solar_probe():
    # Parker Solar Probe: thick black hexagonal Carbon-Carbon heat shield + white bus + swept cooling arrays
    m = MeshBuilder("MODEL_SOLAR_PROBE")
    SHIELD_BLK = (42, 46, 54)
    SHIELD_WHT = (232, 236, 242)
    SILVER     = (190, 200, 212)
    GOLD       = (235, 175, 50)

    # Hexagonal Thermal Protection System (TPS) shield at +Z
    m.add_cylinder_z(0.0, 0.0, 0.28, 0.44, 0.08, 6, SHIELD_BLK)
    m.add_panel_xy(0.0, 0.0, 0.325, 0.56, 0.56, SHIELD_WHT, FLAG_DOUBLE_SIDED)
    # Tapered hexagonal spacecraft bus behind shield
    m.add_cylinder_z(0.0, 0.0, -0.05, 0.24, 0.50, 6, SILVER)
    # Swept small high-temp solar arrays tucked behind shield shadow
    m.add_panel_xz(-0.36, 0.0, -0.22, 0.34, 0.14, GOLD, FLAG_DOUBLE_SIDED | FLAG_SPECULAR)
    m.add_panel_xz( 0.36, 0.0, -0.22, 0.34, 0.14, GOLD, FLAG_DOUBLE_SIDED | FLAG_SPECULAR)
    # Aft FIELDS whip antennas
    m.add_line_pts(0.0, 0.10, -0.30, 0.0, 0.38, -0.68, SILVER)
    m.add_line_pts(0.0, -0.10, -0.30, 0.0, -0.38, -0.68, SILVER)
    return m


def build_lander():
    # Lunar / Planetary Lander: golden octagonal descent stage + 4 landing legs/pads + silver ascent cabin
    m = MeshBuilder("MODEL_LANDER")
    GOLD   = (235, 180, 42)
    WHITE  = (242, 245, 250)
    SILVER = (175, 185, 198)
    DARK   = (60, 66, 76)

    # Descent stage
    m.add_cylinder_y(0.0, -0.12, 0.0, 0.36, 0.24, 8, GOLD)
    # Ascent stage cabin
    m.add_box(0.0, 0.18, 0.0, 0.36, 0.28, 0.34, WHITE)
    m.add_box(0.0, 0.18, 0.19, 0.14, 0.12, 0.06, DARK) # Forward window/dock
    # 4 splayed landing legs + footpads
    for a_deg in (45, 135, 225, 315):
        ar = math.radians(a_deg)
        ux, uz = math.cos(ar), math.sin(ar)
        m.add_line_pts(0.30 * ux, -0.04, 0.30 * uz, 0.64 * ux, -0.46, 0.64 * uz, GOLD)
        m.add_line_pts(0.32 * ux, -0.22, 0.32 * uz, 0.64 * ux, -0.46, 0.64 * uz, SILVER)
        m.add_panel_xz(0.64 * ux, -0.47, 0.64 * uz, 0.16, 0.16, SILVER, FLAG_DOUBLE_SIDED)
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

    total_kb = 0.0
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
        total_kb += size_kb
        print(f"  {m.name}: {len(m.verts)} verts, {len(m.faces)} tris, {len(m.lines)} lines (~{size_kb:.2f} KB Flash)")
    print(f"Total 3D models Flash estimate: ~{total_kb:.2f} KB")


if __name__ == "__main__":
    models = [
        build_iss(),
        build_tiangong(),
        build_telescope(),
        build_jwst(),
        build_deepspace(),
        build_rocket(),
        build_dfh1(),
        build_bluewalker3(),
        build_weather(),
        build_navigation(),
        build_communication(),
        build_debris(),
        build_spaceplane(),
        build_solar_probe(),
        build_lander(),
        build_roman(),
        build_gaia(),
        build_iridium(),
        build_envisat(),
        build_herschel(),
        build_sentinel1(),
        build_fengyun4(),
        build_swift(),
        build_hera(),
    ]
    emit_header(models, os.path.join("src", "core", "sat_models_data.h"))
