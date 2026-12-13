#!/usr/bin/env python3
"""
migry v6.0 — R12 ASCII DXF Generator & Mechanical Clearance Verifier
====================================================================
Pure Python 3 standard-library script that:
  1. Generates R12 ASCII DXF (AC1009) fabrication drawings for CNC / laser cutting:
       - walnut_top_3mm.dxf   (3.0 mm Walnut top plate, 248.6 x 163.6 mm, R7.8)
       - alu_backing_2mm.dxf  (2.0 mm A5052 Aluminum backing, 250.6 x 165.6 mm, R8.5)
       - pi_deck_2mm.dxf      (2.0 mm A5052 Aluminum removable Pi 4B deck)
  2. Runs automated numerical interference & clearance verification (--verify)
     against docs/ENCLOSURE_SPEC.md (v6.0-rev1).

Coordinate Mapping (Spec Y-up -> 2D DXF Top View):
  x_dxf =  X_spec   (-125.0 Left  .. +125.0 Right)
  y_dxf = -Z_spec   (-82.5  Front .. +82.5  Rear)
"""

from __future__ import annotations

import argparse
import math
import os
import sys
from dataclasses import dataclass
from typing import List, Tuple

# ============================================================================
# AUTHORITATIVE SPEC CONSTANTS (1:1 with docs/ENCLOSURE_SPEC.md)
# ============================================================================
W_OUTER = 250.0
D_OUTER = 165.0
H_TOTAL = 70.0
WALL_T = 3.5
BOT_T = 2.5
W_INNER = W_OUTER - 2.0 * WALL_T  # 243.0
D_INNER = D_OUTER - 2.0 * WALL_T  # 158.0

ALU_W, ALU_D, ALU_R = 250.6, 165.6, 8.5
WOOD_W, WOOD_D, WOOD_R = 248.6, 163.6, 7.8

COVER_SKIRT_Y_MIN = 59.0  # Protective cover skirt bottom Y_spec

# 6x M3 mounting holes (X_spec, Z_spec)
M3_COORDS: List[Tuple[float, float]] = [
    (-116.0, -73.5),
    (116.0, -73.5),
    (-116.0, 73.5),
    (116.0, 73.5),
    (0.0, -73.5),
    (0.0, 73.5),
]
M3_BOSS_OD = 8.4
M3_THROUGH_D = 3.4
M3_CSK_D = 6.5

# Top panel cutouts (X_spec, Z_spec)
IPS_POS = (-82.0, -54.0)
IPS_CUT_W, IPS_CUT_D, IPS_CUT_R = 48.0, 30.0, 1.5

EC11_COORDS = [(-38.0, -54.0), (-14.0, -54.0)]
EC11_HOLE_D = 7.2

CHOC_COORDS = [(14.0, -54.0), (34.0, -54.0), (54.0, -54.0), (74.0, -54.0)]
CHOC_CUT_SIZE = 14.0
PAD_LED_COORDS = [(14.0, -64.0), (34.0, -64.0), (54.0, -64.0), (74.0, -64.0)]
PAD_LED_HOLE_D = 3.4
LR_LINK_LED_POS = (24.0, -54.0)
LR_LINK_LED_D = 3.0

REC_POS = (98.0, -54.0)
REC_HOLE_D = 16.2

SW_X_LIST = [-90.0, -30.0, 30.0, 90.0]
SW_Z_LIST = [4.0, 62.0]
SW_HOLE_D = 12.2
SW_LED_DZ = -14.0
SW_LED_HOLE_D = 5.2

BRAND_POS = (0.0, -18.0)
BRAND_W, BRAND_D = 56.0, 10.5

# Cooling vents (Spec §5.1)
SIDE_VENT_Z_LIST = [14.0, 21.2, 28.4, 35.6, 42.8, 50.0]
SIDE_VENT_W_Z = 3.4
SIDE_VENT_H_Y = 8.0
SIDE_VENT_Y_EXH = 47.0
SIDE_VENT_Y_INT = 16.5

REAR_VENT_X_LIST = [26.0, 37.5, 49.0, 60.5, 72.0, 83.5]
REAR_VENT_W_X = 7.5
REAR_VENT_H_Y = 4.2
REAR_VENT_Y = 53.5

# Side switches (Spec §3.2)
SIDE_SW_Y = 34.0
SIDE_SW_Z = -38.0
WL_BRACKET_Z_HALF = 18.5 / 2.0  # 9.25 mm
PWR_FLANGE_Z_HALF = 18.0 / 2.0  # 9.00 mm
PWR_BARREL_X_INNER = 125.0 - 16.5  # +108.5 mm (Spec §3.2)

# Rear 10 ports (Spec §3.1)
# (name, x_spec, hole_w, collar_od_or_w, body_w)
REAR_PORTS = [
    ("IN 1 (6.3mm)", -104.0, 9.6, 15.4, 11.0),
    ("IN 2 (6.3mm)", -81.0, 9.6, 15.4, 11.0),
    ("IN 3 (6.3mm)", -58.0, 9.6, 15.4, 11.0),
    ("OUT L (6.3mm)", -33.0, 9.6, 15.4, 11.0),
    ("OUT R (6.3mm)", -10.0, 9.6, 15.4, 11.0),
    ("HP (3.5mm)", 12.0, 6.2, 10.0, 11.0),
    ("EXP (6.3mm TRS)", 35.0, 9.6, 15.4, 11.0),
    ("FS (6.3mm TRS)", 58.0, 9.6, 15.4, 11.0),
    ("DC 9V (2.1mm)", 82.0, 8.2, 12.0, 11.0),
    ("PD 9V (USB-C)", 104.0, 11.6, 14.0, 11.5),
]

# Battery bay & Pi 4B deck (Spec §4.2 & §4.3)
BAT_MAX_W, BAT_MAX_D, BAT_MAX_H = 105.0, 70.0, 20.0
BAT_FRONT_Z_INNER = 2.5 - 1.25  # +1.25 mm (front divider inner face)
BAT_LEFT_X_INNER = 3.5 + 1.25   # +4.75 mm (left divider inner face)
BAT_FOAM_T = 1.8

DECK_W, DECK_D, DECK_T = 100.0, 72.0, 2.0
DECK_CX, DECK_CZ = 54.0, -33.5
DECK_Y_BOT = 25.5
DECK_INSULATION_T = 1.2  # 1.0 mm nominal, 1.2 mm max in 3D model
DECK_TAB_X_LIST = [20.0, 88.0]
DECK_TAB_W = 14.0
DECK_TAB_PROTRUDE = 6.5
DECK_THUMB_X_LIST = [14.0, 94.0]
DECK_THUMB_Z = 2.5
DECK_THUMB_HOLE_D = 3.4
DECK_EAR_W = 14.0
DECK_EAR_PROTRUDE = 4.0
PI_MOUNT_COORDS = [(25.0, -57.5), (83.0, -57.5), (25.0, -8.5), (83.0, -8.5)]
PI_MOUNT_HOLE_D = 2.8


# ============================================================================
# MINIMAL VALID R12 ASCII DXF WRITER (AC1009 — LINE / ARC / CIRCLE ONLY)
# ============================================================================
class R12DxfWriter:
    """Writes strictly valid AutoCAD R12 (AC1009) ASCII DXF files in mm."""

    LAYERS = [
        ("OUTLINE", 7),          # White/Black: outer cut perimeter
        ("CUTOUT", 1),           # Red: through cutouts
        ("DRILL", 3),            # Green: mounting drill holes
        ("COUNTERSINK", 5),      # Blue: countersink reference
        ("PHASE3_RESERVED", 6),  # Magenta: Phase 3 optional cutouts
        ("ENGRAVE", 4),          # Cyan: laser engraving reference
    ]

    def __init__(self) -> None:
        self.entities: List[str] = []
        self._xs: List[float] = []
        self._ys: List[float] = []

    def _track(self, x: float, y: float) -> None:
        self._xs.append(x)
        self._ys.append(y)

    def add_line(self, x1: float, y1: float, x2: float, y2: float, layer: str = "OUTLINE") -> None:
        self._track(x1, y1)
        self._track(x2, y2)
        self.entities.append(
            f"0\nLINE\n8\n{layer}\n"
            f"10\n{x1:.4f}\n20\n{y1:.4f}\n30\n0.0\n"
            f"11\n{x2:.4f}\n21\n{y2:.4f}\n31\n0.0\n"
        )

    def add_arc(
        self, cx: float, cy: float, r: float, start_deg: float, end_deg: float, layer: str = "OUTLINE"
    ) -> None:
        self._track(cx - r, cy - r)
        self._track(cx + r, cy + r)
        self.entities.append(
            f"0\nARC\n8\n{layer}\n"
            f"10\n{cx:.4f}\n20\n{cy:.4f}\n30\n0.0\n"
            f"40\n{r:.4f}\n50\n{start_deg:.4f}\n51\n{end_deg:.4f}\n"
        )

    def add_circle(self, cx: float, cy: float, diameter: float, layer: str = "DRILL") -> None:
        r = diameter / 2.0
        self._track(cx - r, cy - r)
        self._track(cx + r, cy + r)
        self.entities.append(
            f"0\nCIRCLE\n8\n{layer}\n"
            f"10\n{cx:.4f}\n20\n{cy:.4f}\n30\n0.0\n"
            f"40\n{r:.4f}\n"
        )

    def add_rect(self, cx: float, cy: float, w: float, h: float, layer: str = "CUTOUT") -> None:
        x0, x1 = cx - w / 2.0, cx + w / 2.0
        y0, y1 = cy - h / 2.0, cy + h / 2.0
        self.add_line(x0, y0, x1, y0, layer)
        self.add_line(x1, y0, x1, y1, layer)
        self.add_line(x1, y1, x0, y1, layer)
        self.add_line(x0, y1, x0, y0, layer)

    def add_rounded_rect(
        self, cx: float, cy: float, w: float, h: float, r: float, layer: str = "OUTLINE"
    ) -> None:
        if r <= 0.0:
            self.add_rect(cx, cy, w, h, layer)
            return
        r = min(r, w / 2.0 - 0.01, h / 2.0 - 0.01)
        x0, x1 = cx - w / 2.0, cx + w / 2.0
        y0, y1 = cy - h / 2.0, cy + h / 2.0
        # 4 straight sides
        self.add_line(x0 + r, y0, x1 - r, y0, layer)
        self.add_line(x1, y0 + r, x1, y1 - r, layer)
        self.add_line(x1 - r, y1, x0 + r, y1, layer)
        self.add_line(x0, y1 - r, x0, y0 + r, layer)
        # 4 corner arcs (CCW)
        self.add_arc(x1 - r, y0 + r, r, 270.0, 360.0, layer)
        self.add_arc(x1 - r, y1 - r, r, 0.0, 90.0, layer)
        self.add_arc(x0 + r, y1 - r, r, 90.0, 180.0, layer)
        self.add_arc(x0 + r, y0 + r, r, 180.0, 270.0, layer)

    def add_closed_polygon(self, pts: List[Tuple[float, float]], layer: str = "OUTLINE") -> None:
        n = len(pts)
        for i in range(n):
            x1, y1 = pts[i]
            x2, y2 = pts[(i + 1) % n]
            self.add_line(x1, y1, x2, y2, layer)

    def render(self) -> str:
        xmin = min(self._xs) if self._xs else 0.0
        xmax = max(self._xs) if self._xs else 0.0
        ymin = min(self._ys) if self._ys else 0.0
        ymax = max(self._ys) if self._ys else 0.0

        parts: List[str] = []
        # HEADER
        parts.append(
            "0\nSECTION\n2\nHEADER\n"
            "9\n$ACADVER\n1\nAC1009\n"
            "9\n$MEASUREMENT\n70\n1\n"
            f"9\n$EXTMIN\n10\n{xmin:.4f}\n20\n{ymin:.4f}\n30\n0.0\n"
            f"9\n$EXTMAX\n10\n{xmax:.4f}\n20\n{ymax:.4f}\n30\n0.0\n"
            "0\nENDSEC\n"
        )
        # TABLES (LAYER)
        parts.append(
            "0\nSECTION\n2\nTABLES\n"
            f"0\nTABLE\n2\nLAYER\n70\n{len(self.LAYERS)}\n"
        )
        for lname, color in self.LAYERS:
            parts.append(
                f"0\nLAYER\n2\n{lname}\n70\n0\n62\n{color}\n6\nCONTINUOUS\n"
            )
        parts.append("0\nENDTAB\n0\nENDSEC\n")
        # ENTITIES
        parts.append("0\nSECTION\n2\nENTITIES\n")
        parts.extend(self.entities)
        parts.append("0\nENDSEC\n0\nEOF\n")
        return "".join(parts)

    def write(self, path: str) -> None:
        with open(path, "w", encoding="ascii", newline="\n") as f:
            f.write(self.render())


def _spec_to_dxf(x_spec: float, z_spec: float) -> Tuple[float, float]:
    """Map Spec (X, Z) to 2D DXF Top-View (x, y)."""
    return (x_spec, -z_spec)


def _add_shared_top_cutouts(dxf: R12DxfWriter, include_countersinks: bool, include_brand: bool) -> None:
    # 2.0" IPS Display window (48 x 30 mm, R1.5)
    ix, iy = _spec_to_dxf(*IPS_POS)
    dxf.add_rounded_rect(ix, iy, IPS_CUT_W, IPS_CUT_D, IPS_CUT_R, layer="CUTOUT")

    # EC11 x2 (Phase 3 reserved)
    for x, z in EC11_COORDS:
        cx, cy = _spec_to_dxf(x, z)
        dxf.add_circle(cx, cy, EC11_HOLE_D, layer="PHASE3_RESERVED")

    # Kailh Choc x4 (Phase 3 reserved)
    for x, z in CHOC_COORDS:
        cx, cy = _spec_to_dxf(x, z)
        dxf.add_rect(cx, cy, CHOC_CUT_SIZE, CHOC_CUT_SIZE, layer="PHASE3_RESERVED")

    # PAD LEDs x4 + L/R Link LED x1
    for x, z in PAD_LED_COORDS:
        cx, cy = _spec_to_dxf(x, z)
        dxf.add_circle(cx, cy, PAD_LED_HOLE_D, layer="DRILL")
    lx, ly = _spec_to_dxf(*LR_LINK_LED_POS)
    dxf.add_circle(lx, ly, LR_LINK_LED_D, layer="DRILL")

    # Top-Right REC button
    rx, ry = _spec_to_dxf(*REC_POS)
    dxf.add_circle(rx, ry, REC_HOLE_D, layer="CUTOUT")

    # 8x Footswitches + 8x SW LEDs
    for swx in SW_X_LIST:
        for swz in SW_Z_LIST:
            cx, cy = _spec_to_dxf(swx, swz)
            dxf.add_circle(cx, cy, SW_HOLE_D, layer="CUTOUT")
            slx, sly = _spec_to_dxf(swx, swz + SW_LED_DZ)
            dxf.add_circle(slx, sly, SW_LED_HOLE_D, layer="DRILL")

    # 6x M3 mounting holes (+ countersink ring for walnut)
    for x, z in M3_COORDS:
        cx, cy = _spec_to_dxf(x, z)
        dxf.add_circle(cx, cy, M3_THROUGH_D, layer="DRILL")
        if include_countersinks:
            dxf.add_circle(cx, cy, M3_CSK_D, layer="COUNTERSINK")

    # Optional laser-engrave brand area reference on walnut
    if include_brand:
        bx, by = _spec_to_dxf(*BRAND_POS)
        dxf.add_rect(bx, by, BRAND_W, BRAND_D, layer="ENGRAVE")


def generate_walnut_top_dxf(out_path: str) -> None:
    dxf = R12DxfWriter()
    dxf.add_rounded_rect(0.0, 0.0, WOOD_W, WOOD_D, WOOD_R, layer="OUTLINE")
    _add_shared_top_cutouts(dxf, include_countersinks=True, include_brand=True)
    dxf.write(out_path)


def generate_alu_backing_dxf(out_path: str) -> None:
    dxf = R12DxfWriter()
    dxf.add_rounded_rect(0.0, 0.0, ALU_W, ALU_D, ALU_R, layer="OUTLINE")
    _add_shared_top_cutouts(dxf, include_countersinks=False, include_brand=False)
    dxf.write(out_path)


def generate_pi_deck_dxf(out_path: str) -> None:
    """
    Generate single contiguous 2D profile for the 2.0 mm A5052 Aluminum Pi 4B Deck,
    centered around the deck center (0, 0) for CNC / laser fabrication.
    Local coords: lx = X_spec - DECK_CX, ly = -(Z_spec - DECK_CZ)
    """
    dxf = R12DxfWriter()

    def to_local(x_spec: float, z_spec: float) -> Tuple[float, float]:
        return (x_spec - DECK_CX, -(z_spec - DECK_CZ))

    x_left = DECK_CX - DECK_W / 2.0    # +4.0
    x_right = DECK_CX + DECK_W / 2.0   # +104.0
    z_rear = DECK_CZ - DECK_D / 2.0    # -69.5  (top in DXF: +36.0)
    z_front = DECK_CZ + DECK_D / 2.0   # +2.5   (bottom in DXF: -36.0)
    z_tab_tip = z_rear - DECK_TAB_PROTRUDE    # -76.0
    z_ear_tip = z_front + DECK_EAR_PROTRUDE   # +6.5

    t1_l, t1_r = DECK_TAB_X_LIST[0] - DECK_TAB_W / 2.0, DECK_TAB_X_LIST[0] + DECK_TAB_W / 2.0
    t2_l, t2_r = DECK_TAB_X_LIST[1] - DECK_TAB_W / 2.0, DECK_TAB_X_LIST[1] + DECK_TAB_W / 2.0
    e1_l, e1_r = DECK_THUMB_X_LIST[0] - DECK_EAR_W / 2.0, DECK_THUMB_X_LIST[0] + DECK_EAR_W / 2.0
    e2_l, e2_r = DECK_THUMB_X_LIST[1] - DECK_EAR_W / 2.0, DECK_THUMB_X_LIST[1] + DECK_EAR_W / 2.0

    # Trace closed CCW outer perimeter in (X_spec, Z_spec) -> converted to local DXF
    outline_spec = [
        # Start front-left corner, walk along front edge with 2 thumbscrew ears
        (x_left, z_front),
        (e1_l, z_front),
        (e1_l, z_ear_tip),
        (e1_r, z_ear_tip),
        (e1_r, z_front),
        (e2_l, z_front),
        (e2_l, z_ear_tip),
        (e2_r, z_ear_tip),
        (e2_r, z_front),
        (x_right, z_front),
        # Right edge up to rear-right corner
        (x_right, z_rear),
        # Rear edge right-to-left with 2 slide-in hook tabs
        (t2_r, z_rear),
        (t2_r, z_tab_tip),
        (t2_l, z_tab_tip),
        (t2_l, z_rear),
        (t1_r, z_rear),
        (t1_r, z_tab_tip),
        (t1_l, z_tab_tip),
        (t1_l, z_rear),
        (x_left, z_rear),
    ]
    dxf.add_closed_polygon([to_local(x, z) for x, z in outline_spec], layer="OUTLINE")

    # Front M3 knurled thumbscrew holes x2
    for tx in DECK_THUMB_X_LIST:
        lx, ly = to_local(tx, DECK_THUMB_Z)
        dxf.add_circle(lx, ly, DECK_THUMB_HOLE_D, layer="DRILL")

    # Pi 4B M2.5 mounting holes x4 (58 x 49 mm pitch)
    for px, pz in PI_MOUNT_COORDS:
        lx, ly = to_local(px, pz)
        dxf.add_circle(lx, ly, PI_MOUNT_HOLE_D, layer="DRILL")

    dxf.write(out_path)


# ============================================================================
# AUTOMATED NUMERICAL INTERFERENCE & CLEARANCE VERIFICATION (--verify)
# ============================================================================
@dataclass
class Cutout2D:
    name: str
    kind: str  # "circle" or "rect"
    cx: float
    cz: float
    w: float   # diameter for circle, width (X) for rect
    d: float   # diameter for circle, depth (Z) for rect


def _cutout_edge_clearance(c: Cutout2D, plate_w: float, plate_d: float) -> float:
    half_x = c.w / 2.0
    half_z = c.d / 2.0
    return min(
        (plate_w / 2.0) - (abs(c.cx) + half_x),
        (plate_d / 2.0) - (abs(c.cz) + half_z),
    )


def _pairwise_cutout_gap(a: Cutout2D, b: Cutout2D) -> float:
    """Exact minimum Euclidean gap between two 2D cutouts (negative = overlap)."""
    if a.kind == "circle" and b.kind == "circle":
        dist = math.hypot(a.cx - b.cx, a.cz - b.cz)
        return dist - (a.w / 2.0 + b.w / 2.0)
    if a.kind == "rect" and b.kind == "rect":
        dx = max(0.0, abs(a.cx - b.cx) - (a.w + b.w) / 2.0)
        dz = max(0.0, abs(a.cz - b.cz) - (a.d + b.d) / 2.0)
        if dx == 0.0 and dz == 0.0:
            # Overlapping: return negative penetration depth
            ox = (a.w + b.w) / 2.0 - abs(a.cx - b.cx)
            oz = (a.d + b.d) / 2.0 - abs(a.cz - b.cz)
            return -min(ox, oz)
        return math.hypot(dx, dz)
    # One circle, one rect
    circ, rect = (a, b) if a.kind == "circle" else (b, a)
    rx0, rx1 = rect.cx - rect.w / 2.0, rect.cx + rect.w / 2.0
    rz0, rz1 = rect.cz - rect.d / 2.0, rect.cz + rect.d / 2.0
    nearest_x = min(max(circ.cx, rx0), rx1)
    nearest_z = min(max(circ.cz, rz0), rz1)
    dist = math.hypot(circ.cx - nearest_x, circ.cz - nearest_z)
    return dist - circ.w / 2.0


def run_verification() -> bool:
    all_ok = True
    results: List[Tuple[str, bool, str]] = []

    # ------------------------------------------------------------------
    # CHECK 1: Every cooling vent slot sits strictly below cover skirt
    #          (Y_max < 59.0 mm) with >= 2.0 mm margin
    # ------------------------------------------------------------------
    vent_entries = []
    for side in ("Left", "Right"):
        for i, vz in enumerate(SIDE_VENT_Z_LIST, 1):
            vent_entries.append((f"{side} Exhaust #{i} (Z={vz:+.1f})", SIDE_VENT_Y_EXH + SIDE_VENT_H_Y / 2.0))
            vent_entries.append((f"{side} Intake  #{i} (Z={vz:+.1f})", SIDE_VENT_Y_INT + SIDE_VENT_H_Y / 2.0))
    for i, vx in enumerate(REAR_VENT_X_LIST, 1):
        vent_entries.append((f"Rear Exhaust  #{i} (X={vx:+.1f})", REAR_VENT_Y + REAR_VENT_H_Y / 2.0))

    worst_name, worst_ymax = max(vent_entries, key=lambda kv: kv[1])
    vent_margin = COVER_SKIRT_Y_MIN - worst_ymax
    c1_pass = (worst_ymax < COVER_SKIRT_Y_MIN) and (vent_margin >= 2.0)
    results.append((
        "1. Cooling Vents vs Cover Skirt (Y_max < 59.0 mm, margin >= 2.0 mm)",
        c1_pass,
        f"Checked {len(vent_entries)} slots; worst={worst_name} Y_max={worst_ymax:.2f} mm, "
        f"margin=+{vent_margin:.2f} mm (side exhaust Y_max={SIDE_VENT_Y_EXH + SIDE_VENT_H_Y / 2.0:.2f} mm, "
        f"rear exhaust Y_max={REAR_VENT_Y + REAR_VENT_H_Y / 2.0:.2f} mm)",
    ))

    # ------------------------------------------------------------------
    # CHECK 2: Side switches do not overlap side cooling vents
    #          (+ Power SW internal barrel clears Pi 4B deck)
    # ------------------------------------------------------------------
    vent_z_min = min(SIDE_VENT_Z_LIST) - SIDE_VENT_W_Z / 2.0  # +12.3 mm
    wl_z_max = SIDE_SW_Z + WL_BRACKET_Z_HALF                  # -28.75 mm
    pwr_z_max = SIDE_SW_Z + PWR_FLANGE_Z_HALF                 # -29.00 mm
    gap_left_sw = vent_z_min - wl_z_max
    gap_right_sw = vent_z_min - pwr_z_max
    deck_x_max = DECK_CX + DECK_W / 2.0                       # +104.0 mm
    pwr_barrel_gap = PWR_BARREL_X_INNER - deck_x_max          # +4.5 mm
    c2_pass = (gap_left_sw > 0.0) and (gap_right_sw > 0.0) and (pwr_barrel_gap >= 2.0)
    results.append((
        "2. Side Switches vs Side Vents & Internal Pi Deck Clearance",
        c2_pass,
        f"Left WL SW->vent Z-gap=+{gap_left_sw:.2f} mm, Right PWR SW->vent Z-gap=+{gap_right_sw:.2f} mm, "
        f"Right PWR barrel (X=+{PWR_BARREL_X_INNER:.1f}) vs Pi deck (X=+{deck_x_max:.1f})=+{pwr_barrel_gap:.2f} mm",
    ))

    # ------------------------------------------------------------------
    # CHECK 3: Rear 10 ports spacing (no nut/collar overlap) & wall/boss clearance
    # ------------------------------------------------------------------
    min_collar_gap = float("inf")
    min_collar_pair = ""
    for i in range(len(REAR_PORTS) - 1):
        n1, x1, _, c1, _ = REAR_PORTS[i]
        n2, x2, _, c2, _ = REAR_PORTS[i + 1]
        gap = (x2 - x1) - (c1 / 2.0 + c2 / 2.0)
        if gap < min_collar_gap:
            min_collar_gap = gap
            min_collar_pair = f"{n1} <-> {n2}"

    inner_x_half = W_INNER / 2.0  # 121.5 mm
    min_wall_gap = float("inf")
    min_boss_gap = float("inf")
    rear_boss_xs = [-116.0, 0.0, 116.0]
    for name, x, _, collar, body_w in REAR_PORTS:
        w_gap = inner_x_half - (abs(x) + max(collar, body_w) / 2.0)
        min_wall_gap = min(min_wall_gap, w_gap)
        for bx in rear_boss_xs:
            b_gap = abs(x - bx) - (body_w / 2.0 + M3_BOSS_OD / 2.0)
            min_boss_gap = min(min_boss_gap, b_gap)

    c3_pass = (min_collar_gap >= 2.0) and (min_wall_gap >= 2.0) and (min_boss_gap > 0.0)
    results.append((
        "3. Rear 10 Ports Collar Spacing & Internal Wall / Boss Clearance",
        c3_pass,
        f"Min collar gap=+{min_collar_gap:.2f} mm ({min_collar_pair}), "
        f"min inner-wall clearance=+{min_wall_gap:.2f} mm, min rear-boss clearance=+{min_boss_gap:.2f} mm",
    ))

    # ------------------------------------------------------------------
    # CHECK 4: Top panel cutouts (IPS, EC11x2, Chocx4, SW1-8, REC, M3x6)
    #          zero overlap & >= 2.0 mm edge margin
    # ------------------------------------------------------------------
    top_cutouts: List[Cutout2D] = [
        Cutout2D("IPS_2.0", "rect", IPS_POS[0], IPS_POS[1], IPS_CUT_W, IPS_CUT_D),
        Cutout2D("REC_SW", "circle", REC_POS[0], REC_POS[1], REC_HOLE_D, REC_HOLE_D),
    ]
    for idx, (x, z) in enumerate(EC11_COORDS, 1):
        top_cutouts.append(Cutout2D(f"EC11_{idx}", "circle", x, z, EC11_HOLE_D, EC11_HOLE_D))
    for idx, (x, z) in enumerate(CHOC_COORDS, 1):
        top_cutouts.append(Cutout2D(f"CHOC_{idx}", "rect", x, z, CHOC_CUT_SIZE, CHOC_CUT_SIZE))
    sw_idx = 1
    for swz in SW_Z_LIST:
        for swx in SW_X_LIST:
            top_cutouts.append(Cutout2D(f"SW{sw_idx}", "circle", swx, swz, SW_HOLE_D, SW_HOLE_D))
            top_cutouts.append(Cutout2D(f"SW{sw_idx}_LED", "circle", swx, swz + SW_LED_DZ, SW_LED_HOLE_D, SW_LED_HOLE_D))
            sw_idx += 1
    for idx, (x, z) in enumerate(PAD_LED_COORDS, 1):
        top_cutouts.append(Cutout2D(f"PAD{idx}_LED", "circle", x, z, PAD_LED_HOLE_D, PAD_LED_HOLE_D))
    top_cutouts.append(Cutout2D("LR_LINK_LED", "circle", LR_LINK_LED_POS[0], LR_LINK_LED_POS[1], LR_LINK_LED_D, LR_LINK_LED_D))
    for idx, (x, z) in enumerate(M3_COORDS, 1):
        # Check against walnut countersink outer diameter (strictest envelope)
        top_cutouts.append(Cutout2D(f"M3_{idx}_CSK", "circle", x, z, M3_CSK_D, M3_CSK_D))

    min_pair_gap = float("inf")
    min_pair_names = ""
    for i in range(len(top_cutouts)):
        for j in range(i + 1, len(top_cutouts)):
            g = _pairwise_cutout_gap(top_cutouts[i], top_cutouts[j])
            if g < min_pair_gap:
                min_pair_gap = g
                min_pair_names = f"{top_cutouts[i].name} <-> {top_cutouts[j].name}"

    min_edge_gap = float("inf")
    min_edge_name = ""
    for c in top_cutouts:
        # Walnut top (248.6 x 163.6) is smaller than alu backing (250.6 x 165.6) -> strictest
        eg = _cutout_edge_clearance(c, WOOD_W, WOOD_D)
        if eg < min_edge_gap:
            min_edge_gap = eg
            min_edge_name = c.name

    c4_pass = (min_pair_gap > 0.0) and (min_edge_gap >= 2.0)
    results.append((
        "4. Top Panel Cutouts Zero Overlap & >= 2.0 mm Edge Margin",
        c4_pass,
        f"Checked {len(top_cutouts)} cutouts; min pairwise gap=+{min_pair_gap:.2f} mm ({min_pair_names}), "
        f"min walnut-edge margin=+{min_edge_gap:.2f} mm ({min_edge_name})",
    ))

    # ------------------------------------------------------------------
    # CHECK 5: Battery bay (105 x 70 x 20 mm) clears Pi 4B deck above it
    #          and fits within horizontal L-divider + inner shell walls
    # ------------------------------------------------------------------
    bat_top_y = BOT_T + BAT_MAX_H                               # 22.5 mm
    insul_bot_y = DECK_Y_BOT - DECK_INSULATION_T                # 24.3 mm
    z_clear_insul = insul_bot_y - bat_top_y                     # +1.8 mm
    z_clear_deck = DECK_Y_BOT - bat_top_y                       # +3.0 mm

    bay_avail_x = (W_INNER / 2.0) - (BAT_LEFT_X_INNER + BAT_FOAM_T)   # 121.5 - 6.55 = 114.95 mm
    bay_avail_z = (BAT_FRONT_Z_INNER - BAT_FOAM_T) - (-D_INNER / 2.0) # -0.55 - (-79.0) = 78.45 mm
    c5_pass = (
        (z_clear_insul > 0.0)
        and (z_clear_deck >= 2.0)
        and (bay_avail_x >= BAT_MAX_W)
        and (bay_avail_z >= BAT_MAX_D)
    )
    results.append((
        "5. Battery Bay (105 x 70 x 20 mm) vs Pi 4B Deck & Internal Bay Envelope",
        c5_pass,
        f"Vertical: battery top Y={bat_top_y:.1f} mm vs insulation bottom Y={insul_bot_y:.1f} mm "
        f"(+{z_clear_insul:.1f} mm) / alu deck bottom Y={DECK_Y_BOT:.1f} mm (+{z_clear_deck:.1f} mm); "
        f"Horizontal clear bay={bay_avail_x:.2f} x {bay_avail_z:.2f} mm >= {BAT_MAX_W:.0f} x {BAT_MAX_D:.0f} mm",
    ))

    print("=" * 76)
    print("migry v6.0 ENCLOSURE MECHANICAL INTERFERENCE & CLEARANCE VERIFICATION")
    print("=" * 76)
    for title, ok, detail in results:
        status = "PASS" if ok else "FAIL"
        print(f"[{status}] {title}")
        print(f"       {detail}")
        if not ok:
            all_ok = False
    print("-" * 76)
    print(f"OVERALL RESULT: {'100% PASS (5/5 checks passed)' if all_ok else 'FAILED'}")
    print("=" * 76)
    return all_ok


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Generate migry v6.0 R12 ASCII DXF fabrication files and run clearance verification."
    )
    parser.add_argument(
        "--out-dir",
        default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "dxf"),
        help="Output directory for generated DXF files (default: hardware/enclosure/dxf)",
    )
    parser.add_argument(
        "--verify",
        action="store_true",
        help="Run automated numerical interference & clearance verification checks",
    )
    parser.add_argument(
        "--verify-only",
        action="store_true",
        help="Only run verification checks without writing DXF files",
    )
    args = parser.parse_args()

    if not args.verify_only:
        os.makedirs(args.out_dir, exist_ok=True)
        walnut_path = os.path.join(args.out_dir, "walnut_top_3mm.dxf")
        alu_path = os.path.join(args.out_dir, "alu_backing_2mm.dxf")
        deck_path = os.path.join(args.out_dir, "pi_deck_2mm.dxf")

        generate_walnut_top_dxf(walnut_path)
        generate_alu_backing_dxf(alu_path)
        generate_pi_deck_dxf(deck_path)

        print("Generated R12 ASCII DXF files:")
        for p in (walnut_path, alu_path, deck_path):
            size = os.path.getsize(p)
            print(f"  - {p} ({size:,} bytes)")

    if args.verify or args.verify_only:
        ok = run_verification()
        return 0 if ok else 1

    return 0


if __name__ == "__main__":
    sys.exit(main())
