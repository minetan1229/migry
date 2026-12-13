// ============================================================================
// migry v6.0 Parametric Enclosure & Mechanical CAD Model (OpenSCAD)
// ============================================================================
// Authoritative Spec : docs/ENCLOSURE_SPEC.md (v6.0-rev1)
// 3D Visualizer Ref  : hardware/visualizer/migry_v6_3d.html (buildV6Model)
//
// COORDINATE MAPPING (Spec Right-Handed Y-up  -->  OpenSCAD Z-up):
//   x_cad =  X_spec   (-125.0 Left  .. +125.0 Right,  W = 250.0 mm)
//   y_cad = -Z_spec   (-82.5  Front .. +82.5  Rear,   D = 165.0 mm)
//   z_cad =  Y_spec   (  0.0  Floor .. +70.0  Top,    H =  70.0 mm)
//
// This pure +90 deg X-rotation preserves right-handedness with zero mirroring
// and places every single-part STL flat on the XY build plate (z >= 0).
//
// EXPORT EXAMPLES:
//   openscad -D 'PART="body"'             -o stl/migry_v6_body.stl             migry_v6_enclosure.scad
//   openscad -D 'PART="protective_cover"' -o stl/migry_v6_protective_cover.stl migry_v6_enclosure.scad
//   openscad -D 'PART="battery_divider"'  -o stl/migry_v6_battery_divider.stl  migry_v6_enclosure.scad
//   openscad -D 'PART="walnut_top"'       -o stl/migry_v6_walnut_top.stl       migry_v6_enclosure.scad
//   openscad -D 'PART="alu_backing"'      -o stl/migry_v6_alu_backing.stl      migry_v6_enclosure.scad
//   openscad -D 'PART="pi_deck"'          -o stl/migry_v6_pi_deck.stl          migry_v6_enclosure.scad
// ============================================================================

/* [Part Selector] */
// Supported: "assembly", "body", "walnut_top", "alu_backing",
//            "pi_deck", "protective_cover", "battery_divider"
PART = "assembly";

/* [Feature Toggles] */
// Include Phase 3 reserved cutouts (EC11 x2, Kailh Choc x4, EXP/FS rear jacks)
INCLUDE_PHASE3_CUTOUTS    = true;
// Integrate L-shaped battery divider directly into "body" (set false to print separately)
INTEGRATE_BATTERY_DIVIDER = true;
// Print protective_cover inverted (roof on build plate) when exporting single part
PRINT_COVER_INVERTED      = true;
// Assembly visualization: lift cover slightly to inspect top panel (mm)
ASSEMBLY_COVER_LIFT       = 0.0;
// Assembly visualization: show translucent protective cover in assembly
SHOW_COVER_IN_ASSEMBLY    = true;

/* [Resolution] */
$fn = 48;

// ============================================================================
// 1. MASTER DIMENSIONS (1:1 with docs/ENCLOSURE_SPEC.md)
// ============================================================================
// Outer body envelope
W_OUTER   = 250.0;   // X_spec: -125.0 .. +125.0
D_OUTER   = 165.0;   // Z_spec:  -82.5 ..  +82.5
H_TOTAL   =  70.0;   // Y_spec:    0.0 ..  +70.0
R_OUTER   =   8.5;

// 3D-printed shell (PETG / ABS)
WALL_T    =   3.5;   // Inner cavity: 243.0 x 158.0 mm
BOT_T     =   2.5;   // Y_spec: 0.0 .. 2.5
SHELL_H   =  65.0;   // Y_spec: 0.0 .. 65.0 (bottom 2.5 + sidewall 62.5)
W_INNER   = W_OUTER - 2 * WALL_T;   // 243.0
D_INNER   = D_OUTER - 2 * WALL_T;   // 158.0
R_INNER   = R_OUTER - WALL_T;       // 5.0

// 2.0 mm A5052 Aluminum backing plate (Y_spec: 65.0 .. 67.0)
ALU_W     = 250.6;
ALU_D     = 165.6;
ALU_R     =   8.5;
ALU_T     =   2.0;
ALU_Z0    =  65.0;

// 3.0 mm Walnut top plate (Y_spec: 67.0 .. 70.0, nominal; +0.2 mm adhesive line)
WOOD_W    = 248.6;
WOOD_D    = 163.6;
WOOD_R    =   7.8;
WOOD_T    =   3.0;
WOOD_Z0   =  67.0;

// 5x Rubber feet recesses (Spec §1.3: top dia 13.0, bottom 14.4, H 3.5)
FOOT_COORDS = [
    [-102.0, -64.0],
    [ 102.0, -64.0],
    [-102.0,  64.0],
    [ 102.0,  64.0],
    [   0.0,  25.0]
];
FOOT_RECESS_D     = 13.6;  // Seats 13.0 mm foot top with 0.3 mm radial clearance
FOOT_RECESS_DEPTH =  1.0;  // Leaves 1.5 mm floor thickness under 2.5 mm bottom

// 6x Top/Bottom M3 mounting bosses (Spec §2.3)
M3_BOSS_COORDS = [
    [-116.0, -73.5],
    [ 116.0, -73.5],
    [-116.0,  73.5],
    [ 116.0,  73.5],
    [   0.0, -73.5],
    [   0.0,  73.5]
];
M3_BOSS_OD        = 8.4;
M3_INSERT_D       = 4.3;   // Heat-set M3 brass insert bore (dia 4.2-4.5)
M3_INSERT_DEPTH   = 6.5;
M3_THROUGH_D      = 3.4;   // M3 clearance hole in alu & walnut
M3_CSK_D          = 6.5;   // 90-deg countersink diameter in walnut
M3_CSK_DEPTH      = 1.6;

// ============================================================================
// 2. TOP PANEL CUTOUT COORDINATES (Spec §2.1 & §2.2, in [X_spec, Z_spec])
// ============================================================================
// 2.0" IPS Display
IPS_POS           = [-82.0, -54.0];
IPS_CUT_W         = 48.0;
IPS_CUT_D         = 30.0;
IPS_CUT_R         =  1.5;

// EC11 Rotary Encoders x2 (Phase 3 reserved)
EC11_COORDS       = [[-38.0, -54.0], [-14.0, -54.0]];
EC11_HOLE_D       =  7.2;

// Kailh Choc Auxiliary Switches x4 (Phase 3 reserved) + PAD LEDs + L/R Link LED
CHOC_COORDS       = [[14.0, -54.0], [34.0, -54.0], [54.0, -54.0], [74.0, -54.0]];
CHOC_CUT_SIZE     = 14.0;
PAD_LED_COORDS    = [[14.0, -64.0], [34.0, -64.0], [54.0, -64.0], [74.0, -64.0]];
PAD_LED_HOLE_D    =  3.4;
LR_LINK_LED_POS   = [24.0, -54.0];
LR_LINK_LED_D     =  3.0;

// Top-Right REC Button
REC_POS           = [98.0, -54.0];
REC_HOLE_D        = 16.2;

// 8x Footswitches (PBS-24B-2, 60 x 58 mm pitch) + 8x SW LEDs (dZ = -14 mm)
SW_X_LIST         = [-90.0, -30.0, 30.0, 90.0];
SW_Z_LIST         = [4.0, 62.0];
SW_HOLE_D         = 12.2;
SW_LED_DZ         = -14.0;
SW_LED_HOLE_D     =  5.2;

// ============================================================================
// 3. REAR 10 PORTS & SIDE SWITCHES (Spec §3.1 & §3.2)
// ============================================================================
REAR_PORT_Y       = 31.0;  // Unified center height (Y_spec)
// Format: [X_spec, type, hole_w_or_d, hole_h, is_phase3]
// type: 0 = round hole, 1 = rounded rectangle (USB-C)
REAR_PORTS = [
    [-104.0, 0,  9.6, 0.0, false],  // #1  IN 1   (6.3mm mono)
    [ -81.0, 0,  9.6, 0.0, false],  // #2  IN 2   (6.3mm mono)
    [ -58.0, 0,  9.6, 0.0, false],  // #3  IN 3   (6.3mm mono)
    [ -33.0, 0,  9.6, 0.0, false],  // #4  OUT L  (6.3mm mono)
    [ -10.0, 0,  9.6, 0.0, false],  // #5  OUT R  (6.3mm mono)
    [  12.0, 0,  6.2, 0.0, false],  // #6  HP     (3.5mm stereo)
    [  35.0, 0,  9.6, 0.0, true ],  // #7  EXP    (6.3mm TRS, Phase 3)
    [  58.0, 0,  9.6, 0.0, true ],  // #8  FS     (6.3mm TRS, Phase 3)
    [  82.0, 0,  8.2, 0.0, false],  // #9  DC 9V  (2.1mm DC center-negative)
    [ 104.0, 1, 11.6, 5.6, false]   // #10 PD 9V  (USB-C panel mount)
];

// Side switches (symmetrical at Y_spec = 34.0, Z_spec = -38.0)
SIDE_SW_Y         =  34.0;
SIDE_SW_Z         = -38.0;
// Left rear: SS-12F15 3-way slide switch
WL_SLOT_H         =   4.5;  // Y height
WL_SLOT_D         =  15.0;  // Z length
WL_BRACKET_H      =   7.2;
WL_BRACKET_D      =  18.5;
// Right rear: Power round illuminated pushbutton (phi 16.2 mm)
PWR_SW_HOLE_D     =  16.2;

// ============================================================================
// 4. COOLING VENTS (Spec §5.1 — ALL strictly below cover skirt Y < 59.0 mm)
// ============================================================================
SIDE_VENT_Z_LIST  = [14.0, 21.2, 28.4, 35.6, 42.8, 50.0]; // 6 slots, 7.2 mm pitch
SIDE_VENT_W       =  3.4;  // Z width
SIDE_VENT_H       =  8.0;  // Y height
SIDE_VENT_Y_EXH   = 47.0;  // Y: 43.0 .. 51.0 (8.0 mm below cover skirt 59.0)
SIDE_VENT_Y_INT   = 16.5;  // Y: 12.5 .. 20.5

REAR_VENT_X_LIST  = [26.0, 37.5, 49.0, 60.5, 72.0, 83.5]; // 6 slots, 11.5 mm pitch
REAR_VENT_W       =  7.5;  // X width
REAR_VENT_H       =  4.2;  // Y height
REAR_VENT_Y       = 53.5;  // Y: 51.4 .. 55.6 (3.4 mm below cover skirt 59.0)

// ============================================================================
// 5. INTERNAL LAYOUT (Spec §4.1, §4.2, §4.3)
// ============================================================================
// Central shield divider (X: -6.4..-3.6, Y: 2.5..48.5, Z: -58.0..+66.0)
SHIELD_W          =   2.8;
SHIELD_D          = 124.0;
SHIELD_H          =  46.0;
SHIELD_CX         =  -5.0;
SHIELD_CZ         =   4.0;

// Board 1 (Left Analog + Power, 95 x 85 mm, Y_bot = 7.6 mm -> standoff H = 5.1 mm above floor)
B1_STANDOFF_COORDS = [
    [-104.0, -31.0],
    [ -20.0, -31.0],
    [-104.0,  43.0],
    [ -20.0,  43.0]
];
B1_STANDOFF_H     = 5.1;   // Floor 2.5 + 5.1 = 7.6 mm (Board 1 bottom)

// Board 2 (Front-Right Digital, 95 x 68 mm, Y_bot = 6.6 mm -> standoff H = 4.1 mm above floor)
B2_STANDOFF_COORDS = [
    [13.0, 11.0],
    [99.0, 11.0],
    [13.0, 71.0],
    [99.0, 71.0]
];
B2_STANDOFF_H     = 4.1;   // Floor 2.5 + 4.1 = 6.6 mm (Board 2 bottom)
PCB_STANDOFF_OD   = 7.0;
PCB_STANDOFF_ID   = 4.3;   // M3 heat-set insert (or M3 brass standoff base)

// Battery Bay L-Divider (Capacity 105 x 70 x 20 mm, Spec §4.2)
BAT_DIV_T         =   2.5;
BAT_DIV_H         =  24.0; // Y_spec: 2.5 .. 26.5 (supports Pi deck front edge)
BAT_FRONT_W       = 106.0;
BAT_FRONT_CX      =  55.0;
BAT_FRONT_CZ      =   2.5; // Z_spec: +1.25 .. +3.75
BAT_LEFT_D        =  68.0;
BAT_LEFT_CX       =   3.5; // X_spec: +2.25 .. +4.75
BAT_LEFT_CZ       = -32.0; // Z_spec: -66.0 .. +2.0

// Removable 2.0 mm Aluminum Pi 4B Deck (Spec §4.3)
DECK_W            = 100.0; // X_spec: +4.0 .. +104.0 (4.5 mm clear of Power SW barrel)
DECK_D            =  72.0; // Z_spec: -69.5 .. +2.5
DECK_T            =   2.0; // Y_spec: 25.5 .. 27.5
DECK_CX           =  54.0;
DECK_CZ           = -33.5;
DECK_Z0           =  25.5;
// Rear slide-in hook tabs x2 (X = +20.0, +88.0)
DECK_TAB_X_LIST   = [20.0, 88.0];
DECK_TAB_W        = 14.0;
DECK_TAB_PROTRUDE =  6.5;  // Extends from Z_spec = -69.5 to -76.0
// Rear wall receiving brackets x2 (inside body shell)
BRACKET_W         = 18.0;
BRACKET_D         =  5.5;
BRACKET_H         =  3.5;
BRACKET_CZ        = -76.5;
BRACKET_CY        =  24.0; // Top at 25.75 mm, engages tab bottom at 25.5 mm
// Front knurled thumbscrew mounting ears & holes (X = +14.0, +94.0, Z_spec = +2.5)
DECK_THUMB_X_LIST = [14.0, 94.0];
DECK_THUMB_Z      =  2.5;
DECK_THUMB_HOLE_D =  3.4;
DECK_EAR_W        = 14.0;
DECK_EAR_PROTRUDE =  4.0;  // Extends from Z_spec = +2.5 to +6.5 (clears Board 2 at +7.0)
// Raspberry Pi 4B M2.5 mounting holes (58.0 x 49.0 mm standard pitch)
PI_MOUNT_COORDS   = [
    [25.0, -57.5],
    [83.0, -57.5],
    [25.0,  -8.5],
    [83.0,  -8.5]
];
PI_MOUNT_HOLE_D   =  2.8;

// ============================================================================
// 6. SNAP-ON PROTECTIVE COVER (Spec §6.1 & §6.2)
// ============================================================================
COV_WALL_T        =   2.2;
COV_ROOF_T        =   2.2;
COV_CLEARANCE     =   0.3; // Per side around 250.0 x 165.0 body
COV_W             = W_OUTER + 2 * (COV_WALL_T + COV_CLEARANCE); // 255.0
COV_D             = D_OUTER + 2 * (COV_WALL_T + COV_CLEARANCE); // 170.0
COV_R             =  10.0;
COV_SKIRT_H       =  11.0; // Overlaps body Y_spec = 59.0 .. 70.0
COV_ABOVE_TOP     =  21.0; // Roof outer top at Y_spec = 91.0 (inner ceiling 88.8)
COV_TOTAL_H       = COV_SKIRT_H + COV_ABOVE_TOP; // 32.0
COV_Z0            = H_TOTAL - COV_SKIRT_H;       // 59.0

// 4-point cantilever snap-lock claws & body pockets (X = +/-68.0)
SNAP_X_LIST       = [-68.0, 68.0];
POCKET_W          = 22.0;
POCKET_H          =  4.5;
POCKET_DEPTH      =  1.2;
POCKET_Y          = 60.5;
CLAW_W            = 21.0;
CLAW_H            = 13.5;
CLAW_T            =  2.2;
CLAW_LIP          =  1.5;  // Inward snap engagement lip
TAB_H             =  2.2;
TAB_PROTRUDE      =  4.2;

// ============================================================================
// HELPER MODULES
// ============================================================================

// Convert Spec (X, Z) -> CAD (x, y) on horizontal plane
function sx(x) = x;
function sy(z_spec) = -z_spec;

// 2D rounded rectangle centered at origin
module rrect2d(w, d, r) {
    r_clamped = min(r, min(w, d) / 2 - 0.01);
    offset(r = r_clamped)
        square([w - 2 * r_clamped, d - 2 * r_clamped], center = true);
}

// Extruded rounded prism along Z from z=0..h
module rbox(w, d, h, r) {
    linear_extrude(height = h)
        rrect2d(w, d, r);
}

// Stadium / slot shape in 2D centered at origin
module slot2d(w, h) {
    r = min(w, h) / 2;
    offset(r = r)
        square([max(0.01, w - 2 * r), max(0.01, h - 2 * r)], center = true);
}

// ============================================================================
// PART 1: BATTERY BAY L-DIVIDER (Standalone or Integrated into Body)
// ============================================================================
module battery_divider_part() {
    union() {
        // Front retaining wall (prevents battery sliding into Board 2)
        translate([sx(BAT_FRONT_CX), sy(BAT_FRONT_CZ), 0])
            cube([BAT_FRONT_W, BAT_DIV_T, BAT_DIV_H], center = false);

        // Left retaining wall (clears central shield divider & M3 boss #5)
        translate([sx(BAT_LEFT_CX), sy(BAT_LEFT_CZ), 0])
            cube([BAT_DIV_T, BAT_LEFT_D, BAT_DIV_H], center = false);
    }
}

// Centered version used inside body & standalone export
module battery_divider_geometry() {
    difference() {
        union() {
            // Front wall: X = +2.0..+108.0, Z_spec = +1.25..+3.75, H = 24.0
            translate([sx(BAT_FRONT_CX), sy(BAT_FRONT_CZ), BAT_DIV_H / 2])
                cube([BAT_FRONT_W, BAT_DIV_T, BAT_DIV_H], center = true);

            // Left wall: X = +2.25..+4.75, Z_spec = -66.0..+2.0, H = 24.0
            translate([sx(BAT_LEFT_CX), sy(BAT_LEFT_CZ), BAT_DIV_H / 2])
                cube([BAT_DIV_T, BAT_LEFT_D, BAT_DIV_H], center = true);

            // Widened M3 heat-set insert bosses on front wall for Pi deck thumbscrews
            for (tx = DECK_THUMB_X_LIST) {
                translate([sx(tx), sy(DECK_THUMB_Z), 0])
                    cylinder(d = 7.6, h = BAT_DIV_H);
            }
        }
        // M3 heat-set insert bores on top of front divider wall (Y_spec = 26.5 down)
        for (tx = DECK_THUMB_X_LIST) {
            translate([sx(tx), sy(DECK_THUMB_Z), BAT_DIV_H - M3_INSERT_DEPTH])
                cylinder(d = M3_INSERT_D, h = M3_INSERT_DEPTH + 0.2);
        }
    }
}

// ============================================================================
// PART 2: MAIN 3D-PRINTED ENCLOSURE BODY (PETG / ABS)
// ============================================================================
module enclosure_body() {
    difference() {
        union() {
            // 1. Solid bottom plate + outer hollow shell (Y_spec: 0.0 .. 65.0)
            rbox(W_OUTER, D_OUTER, BOT_T, R_OUTER);
            translate([0, 0, BOT_T])
                linear_extrude(height = SHELL_H - BOT_T)
                    difference() {
                        rrect2d(W_OUTER, D_OUTER, R_OUTER);
                        rrect2d(W_INNER, D_INNER, R_INNER);
                    }

            // 2. 6x Internal M3 mounting bosses (Y_spec: 2.5 .. 65.0)
            for (p = M3_BOSS_COORDS) {
                translate([sx(p[0]), sy(p[1]), BOT_T])
                    cylinder(d = M3_BOSS_OD, h = SHELL_H - BOT_T);
            }

            // 3. Central electromagnetic shield divider (Y_spec: 2.5 .. 48.5)
            //    Leaves rear open wiring channel at Z_spec < -58.0
            translate([sx(SHIELD_CX), sy(SHIELD_CZ), BOT_T + SHIELD_H / 2])
                cube([SHIELD_W, SHIELD_D, SHIELD_H], center = true);

            // 4. Board 1 (Left Analog + Power) 4x M3 standoffs
            for (p = B1_STANDOFF_COORDS) {
                translate([sx(p[0]), sy(p[1]), BOT_T])
                    cylinder(d = PCB_STANDOFF_OD, h = B1_STANDOFF_H);
            }

            // 5. Board 2 (Front-Right Digital) 4x M3 standoffs
            for (p = B2_STANDOFF_COORDS) {
                translate([sx(p[0]), sy(p[1]), BOT_T])
                    cylinder(d = PCB_STANDOFF_OD, h = B2_STANDOFF_H);
            }

            // 6. Rear inner wall Pi 4B deck receiving brackets x2
            for (tx = DECK_TAB_X_LIST) {
                translate([sx(tx), sy(BRACKET_CZ), BRACKET_CY])
                    cube([BRACKET_W, BRACKET_D, BRACKET_H], center = true);
            }

            // 7. Battery bay L-divider (integrated by default)
            if (INTEGRATE_BATTERY_DIVIDER) {
                translate([0, 0, BOT_T])
                    battery_divider_geometry();
            }
        }

        // --- SUBTRACTIONS ---

        // A. 5x Bottom rubber feet recesses (Y_spec: 0.0 .. 1.0)
        for (p = FOOT_COORDS) {
            translate([sx(p[0]), sy(p[1]), -0.1])
                cylinder(d = FOOT_RECESS_D, h = FOOT_RECESS_DEPTH + 0.1);
        }

        // B. 6x Top M3 heat-set brass insert bores (from Y_spec = 65.0 down)
        for (p = M3_BOSS_COORDS) {
            translate([sx(p[0]), sy(p[1]), SHELL_H - M3_INSERT_DEPTH])
                cylinder(d = M3_INSERT_D, h = M3_INSERT_DEPTH + 0.2);
        }

        // C. Board 1 & Board 2 standoff M3 insert/pilot bores
        for (p = B1_STANDOFF_COORDS) {
            translate([sx(p[0]), sy(p[1]), BOT_T + 0.8])
                cylinder(d = PCB_STANDOFF_ID, h = B1_STANDOFF_H);
        }
        for (p = B2_STANDOFF_COORDS) {
            translate([sx(p[0]), sy(p[1]), BOT_T + 0.8])
                cylinder(d = PCB_STANDOFF_ID, h = B2_STANDOFF_H);
        }

        // D. Rear 10 Ports (Z_spec = -82.5 -> y_cad = +82.5, Y_spec = 31.0)
        for (port = REAR_PORTS) {
            px       = port[0];
            ptype    = port[1];
            pw       = port[2];
            ph       = port[3];
            is_p3    = port[4];
            if (!is_p3 || INCLUDE_PHASE3_CUTOUTS) {
                translate([sx(px), D_OUTER / 2, REAR_PORT_Y])
                    rotate([90, 0, 0]) {
                        if (ptype == 0) {
                            cylinder(d = pw, h = WALL_T + 4.0, center = true);
                        } else {
                            linear_extrude(height = WALL_T + 4.0, center = true)
                                slot2d(pw, ph);
                        }
                    }
            }
        }

        // E. Left-rear Wireless 3-way Slide Switch (SS-12F15) at X_spec = -125.0
        translate([-W_OUTER / 2, sy(SIDE_SW_Z), SIDE_SW_Y])
            cube([WALL_T + 4.0, WL_SLOT_D, WL_SLOT_H], center = true);

        // F. Right-rear Power Round Switch (phi 16.2 mm) at X_spec = +125.0
        translate([W_OUTER / 2, sy(SIDE_SW_Z), SIDE_SW_Y])
            rotate([0, 90, 0])
                cylinder(d = PWR_SW_HOLE_D, h = WALL_T + 4.0, center = true);

        // G. Bilateral Side Cooling Vents (24 slots total, Y_max = 51.0 < 59.0)
        for (side = [-1, 1]) {
            for (vz = SIDE_VENT_Z_LIST) {
                // Upper exhaust (Y = 43.0 .. 51.0)
                translate([side * W_OUTER / 2, sy(vz), SIDE_VENT_Y_EXH])
                    rotate([0, 90, 0])
                        linear_extrude(height = WALL_T + 4.0, center = true)
                            slot2d(SIDE_VENT_H, SIDE_VENT_W);
                // Lower intake (Y = 12.5 .. 20.5)
                translate([side * W_OUTER / 2, sy(vz), SIDE_VENT_Y_INT])
                    rotate([0, 90, 0])
                        linear_extrude(height = WALL_T + 4.0, center = true)
                            slot2d(SIDE_VENT_H, SIDE_VENT_W);
            }
        }

        // H. Rear Upper Cooling Vents (6 slots, Y = 51.4 .. 55.6 < 59.0)
        for (vx = REAR_VENT_X_LIST) {
            translate([sx(vx), D_OUTER / 2, REAR_VENT_Y])
                rotate([90, 0, 0])
                    linear_extrude(height = WALL_T + 4.0, center = true)
                        slot2d(REAR_VENT_W, REAR_VENT_H);
        }

        // I. 4x Snap-lock recessed pockets on front & rear outer walls (Y = 60.5)
        for (px = SNAP_X_LIST) {
            for (side_z = [-1, 1]) {
                translate([sx(px), side_z * (D_OUTER / 2 - POCKET_DEPTH / 2 + 0.1), POCKET_Y])
                    cube([POCKET_W, POCKET_DEPTH + 0.2, POCKET_H], center = true);
            }
        }

        // J. Velcro strap pass-through slots under battery bay (floor Z = 0..2.5)
        for (dz_slot = [-31.5, 31.5]) {
            translate([sx(54.0), sy(-33.0 + dz_slot), BOT_T / 2])
                cube([15.0, 2.5, BOT_T + 1.0], center = true);
        }
    }
}

// ============================================================================
// SHARED TOP PANEL 2D CUTOUT PROFILE (Used by both alu_backing & walnut_top)
// ============================================================================
module top_panel_cutouts_2d() {
    // 1. 2.0" IPS Display window (48 x 30 mm)
    translate([sx(IPS_POS[0]), sy(IPS_POS[1])])
        rrect2d(IPS_CUT_W, IPS_CUT_D, IPS_CUT_R);

    // 2. EC11 Rotary Encoders x2 (Phase 3 reserved)
    if (INCLUDE_PHASE3_CUTOUTS) {
        for (p = EC11_COORDS) {
            translate([sx(p[0]), sy(p[1])])
                circle(d = EC11_HOLE_D);
        }
    }

    // 3. Kailh Choc Auxiliary Switches x4 (Phase 3 reserved)
    if (INCLUDE_PHASE3_CUTOUTS) {
        for (p = CHOC_COORDS) {
            translate([sx(p[0]), sy(p[1])])
                square([CHOC_CUT_SIZE, CHOC_CUT_SIZE], center = true);
        }
    }

    // 4. Auxiliary PAD LEDs x4 + L/R Link LED x1
    for (p = PAD_LED_COORDS) {
        translate([sx(p[0]), sy(p[1])])
            circle(d = PAD_LED_HOLE_D);
    }
    translate([sx(LR_LINK_LED_POS[0]), sy(LR_LINK_LED_POS[1])])
        circle(d = LR_LINK_LED_D);

    // 5. Top-Right REC Button (phi 16.2 mm)
    translate([sx(REC_POS[0]), sy(REC_POS[1])])
        circle(d = REC_HOLE_D);

    // 6. 8x Footswitches (PBS-24B-2, phi 12.2 mm) + 8x SW LEDs (phi 5.2 mm)
    for (swx = SW_X_LIST) {
        for (swz = SW_Z_LIST) {
            translate([sx(swx), sy(swz)])
                circle(d = SW_HOLE_D);
            translate([sx(swx), sy(swz + SW_LED_DZ)])
                circle(d = SW_LED_HOLE_D);
        }
    }

    // 7. 6x M3 Mounting Holes (phi 3.4 mm)
    for (p = M3_BOSS_COORDS) {
        translate([sx(p[0]), sy(p[1])])
            circle(d = M3_THROUGH_D);
    }
}

// ============================================================================
// PART 3: 2.0 mm A5052 ALUMINUM BACKING PLATE (CNC / Laser)
// ============================================================================
module alu_backing_plate() {
    linear_extrude(height = ALU_T)
        difference() {
            rrect2d(ALU_W, ALU_D, ALU_R);
            top_panel_cutouts_2d();
        }
}

// ============================================================================
// PART 4: 3.0 mm WALNUT TOP PLATE (CNC / Laser + M3 Countersinks)
// ============================================================================
module walnut_top_plate() {
    difference() {
        linear_extrude(height = WOOD_T)
            difference() {
                rrect2d(WOOD_W, WOOD_D, WOOD_R);
                top_panel_cutouts_2d();
            }

        // 90-degree countersinks on top face for 6x M3 flat-head screws
        for (p = M3_BOSS_COORDS) {
            translate([sx(p[0]), sy(p[1]), WOOD_T - M3_CSK_DEPTH])
                cylinder(d1 = M3_THROUGH_D, d2 = M3_CSK_D, h = M3_CSK_DEPTH + 0.05);
        }
    }
}

// ============================================================================
// PART 5: 2.0 mm ALUMINUM REMOVABLE PI 4B DECK (CNC / Laser)
// ============================================================================
module pi_deck_2d() {
    difference() {
        union() {
            // Main plate: 100 x 72 mm centered at (+54.0, -33.5)
            translate([sx(DECK_CX), sy(DECK_CZ)])
                rrect2d(DECK_W, DECK_D, 2.0);

            // Rear slide-in hook tabs x2 (X = +20.0, +88.0, extending into rear brackets)
            for (tx = DECK_TAB_X_LIST) {
                translate([sx(tx), sy(-69.5 - DECK_TAB_PROTRUDE / 2 + 1.0)])
                    rrect2d(DECK_TAB_W, DECK_TAB_PROTRUDE + 2.0, 1.5);
            }

            // Front knurled thumbscrew mounting ears x2 (enclose phi 3.4 holes at Z = +2.5)
            for (tx = DECK_THUMB_X_LIST) {
                translate([sx(tx), sy(DECK_THUMB_Z + DECK_EAR_PROTRUDE / 2 - 1.0)])
                    rrect2d(DECK_EAR_W, DECK_EAR_PROTRUDE + 2.0, 2.0);
            }
        }

        // Front M3 knurled thumbscrew clearance holes x2
        for (tx = DECK_THUMB_X_LIST) {
            translate([sx(tx), sy(DECK_THUMB_Z)])
                circle(d = DECK_THUMB_HOLE_D);
        }

        // Raspberry Pi 4B M2.5 mounting holes x4 (58 x 49 mm pitch)
        for (p = PI_MOUNT_COORDS) {
            translate([sx(p[0]), sy(p[1])])
                circle(d = PI_MOUNT_HOLE_D);
        }
    }
}

module pi_deck_plate() {
    // Center at origin when exported standalone for convenient CNC/3D layout
    linear_extrude(height = DECK_T)
        pi_deck_2d();
}

// ============================================================================
// PART 6: SNAP-ON PROTECTIVE COVER (Smoked Translucent PETG)
// ============================================================================
module protective_cover_part() {
    cov_in_w = COV_W - 2 * COV_WALL_T; // 250.6
    cov_in_d = COV_D - 2 * COV_WALL_T; // 165.6
    cov_in_r = COV_R - COV_WALL_T;     // 7.8

    union() {
        // Main hollow hood (z = 0 .. COV_TOTAL_H = 32.0, where z=0 corresponds to Y_spec=59.0)
        difference() {
            rbox(COV_W, COV_D, COV_TOTAL_H, COV_R);
            translate([0, 0, -0.1])
                rbox(cov_in_w, cov_in_d, COV_TOTAL_H - COV_ROOF_T + 0.1, cov_in_r);

            // Subtle embossed migry badge recess on outer roof center
            translate([0, 0, COV_TOTAL_H - 0.5])
                linear_extrude(height = 0.6)
                    rrect2d(58.0, 11.0, 2.0);
        }

        // 4x Cantilever snap-lock claws + inward catch lips + outward finger pull tabs
        for (px = SNAP_X_LIST) {
            for (side_y = [-1, 1]) {
                // Outer reinforced claw rib
                translate([sx(px), side_y * (COV_D / 2 + CLAW_T / 2 - 0.3), CLAW_H / 2])
                    cube([CLAW_W, CLAW_T, CLAW_H], center = true);

                // Inward 1.5 mm catch lip engaging body pocket at Y_spec = 60.5 (z_local = 1.5)
                translate([sx(px), side_y * (cov_in_d / 2 - CLAW_LIP / 2 + 0.1), POCKET_Y - COV_Z0])
                    cube([CLAW_W - 1.0, CLAW_LIP + 0.2, 3.2], center = true);

                // Outward finger pull release tab at skirt bottom edge
                translate([sx(px), side_y * (COV_D / 2 + TAB_PROTRUDE / 2), TAB_H / 2])
                    cube([CLAW_W, TAB_PROTRUDE, TAB_H], center = true);
            }
        }
    }
}

// ============================================================================
// ASSEMBLY VIEW (All parts positioned in exact world coordinates)
// ============================================================================
module full_assembly() {
    // 1. Main PETG/ABS body
    color([0.22, 0.27, 0.35])
        enclosure_body();

    // 2. Standalone battery divider if not integrated in body
    if (!INTEGRATE_BATTERY_DIVIDER) {
        color([0.32, 0.38, 0.48])
            translate([0, 0, BOT_T])
                battery_divider_geometry();
    }

    // 3. 2.0 mm A5052 Aluminum backing plate
    color([0.74, 0.79, 0.85])
        translate([0, 0, ALU_Z0])
            alu_backing_plate();

    // 4. 3.0 mm Walnut top plate
    color([0.48, 0.29, 0.16])
        translate([0, 0, WOOD_Z0])
            walnut_top_plate();

    // 5. Removable 2.0 mm Aluminum Pi 4B deck
    color([0.62, 0.70, 0.78])
        translate([0, 0, DECK_Z0])
            pi_deck_plate();

    // 6. Smoked translucent PETG protective cover
    if (SHOW_COVER_IN_ASSEMBLY) {
        color([0.20, 0.25, 0.33, 0.45])
            translate([0, 0, COV_Z0 + ASSEMBLY_COVER_LIFT])
                protective_cover_part();
    }
}

// ============================================================================
// PART DISPATCHER
// ============================================================================
if (PART == "assembly") {
    full_assembly();
} else if (PART == "body") {
    enclosure_body();
} else if (PART == "walnut_top") {
    walnut_top_plate();
} else if (PART == "alu_backing") {
    alu_backing_plate();
} else if (PART == "pi_deck") {
    // Shift to origin for clean standalone export
    translate([-sx(DECK_CX), -sy(DECK_CZ), 0])
        pi_deck_plate();
} else if (PART == "protective_cover") {
    if (PRINT_COVER_INVERTED) {
        // Flip roof-down onto XY build plate so no ceiling support is needed
        translate([0, 0, COV_TOTAL_H])
            rotate([180, 0, 0])
                protective_cover_part();
    } else {
        protective_cover_part();
    }
} else if (PART == "battery_divider") {
    // Shift to origin for clean standalone printing
    translate([-sx(BAT_FRONT_CX), -sy(BAT_LEFT_CZ), 0])
        battery_divider_geometry();
} else {
    echo(str("ERROR: Unknown PART='", PART, "'. Valid: assembly, body, walnut_top, alu_backing, pi_deck, protective_cover, battery_divider"));
}
