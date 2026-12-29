"""
AI Gauntlet - shared parameters and part builders (build123d).

Fabric-free, fully 3D-printable gauntlet:
  * bracer_top     - dorsal forearm shell + streamlined pod (power bank + USB
                     receiver bay) + wrist pivot lugs
  * pod_tail_cap   - screw-on rear cap of the pod (remove to swap the bank)
  * bracer_bottom  - ventral forearm shell (pin hinge on the thumb side,
                     two tool-free snap clasps on the pinky side)
  * wrist_link     - two-pivot link so the wrist can flex
  * hand_shell     - curved armour plate over the back of the hand with the round
                     AMOLED set in it like a jewel (tapered setting, faceted bezel,
                     claw prongs), speaker vents, push-to-talk button hole
  * pod_backplate  - closes the jewel setting from below, presses the board up,
                     locates a 20 mm speaker
  * <finger>_yoke  - swivel that lets each finger splay sideways
  * <finger>_link  - strap pinned to the yoke at one end and to the ring at the other
  * <finger>_ring  - slide-on finger ring with its own hinge ears (same joint as the yoke)

GLOBAL ASSEMBLY FRAME (right arm, palm down):
  +X  along the forearm toward the fingers (wrist end of bracer at X = WRIST_END_X)
  +Y  toward the pinky side (latch side);  -Y = thumb side (hinge side)
  +Z  up, out of the back of the hand / forearm (dorsal)
  The forearm axis lies on the X axis. Units: mm.

Every important dimension is a named parameter below. Measure yourself and edit
WRIST_WIDTH_IN / FOREARM_WIDTH_IN (+ aspect ratios) before printing.
"""

from __future__ import annotations

import math

from build123d import (
    Align,
    Axis,
    Box,
    Circle,
    Cone,
    Cylinder,
    Ellipse,
    Location,
    Plane,
    Pos,
    Rectangle,
    RectangleRounded,
    Rot,
    Polygon,
    revolve,
    Solid,
    Sphere,
    chamfer,
    extrude,
    fillet,
    loft,
)

# ---------------------------------------------------------------------------
# Body measurements (EDIT THESE)
# ---------------------------------------------------------------------------
INCH = 25.4
WRIST_WIDTH_IN = 2.5        # skin width across the wrist (side to side), inches
FOREARM_WIDTH_IN = 3.7      # skin width across the widest part of the forearm, inches
WRIST_WIDTH = WRIST_WIDTH_IN * INCH      # 63.5 mm
FOREARM_WIDTH = FOREARM_WIDTH_IN * INCH  # 94.0 mm
# Tape-measure circumferences (inches). When set, these size the bracer instead of the
# widths above: the circumference is what decides whether the shell closes.
# Measure snug (not tight) at the bracer's wrist end and around the thickest part of the forearm.
WRIST_CIRC_IN = 8.0
FOREARM_CIRC_IN = 13.0
WRIST_ASPECT = 1.40         # wrist width / wrist depth
FOREARM_ASPECT = 1.25       # forearm width / forearm depth
COMFORT_CLEARANCE = 4.5     # radial air gap between skin and shell (3.0 -> 4.5 on 2026-12-24: fit was
                            # snug). +1 mm here = +6.3 mm (1/4 in) of inside circumference, all round
# Side-to-side tightening at the elbow end (mm per side), tapering to 0 at the wrist.
# Top-to-bottom is left alone. Raise it if the forearm end still has side play.
FOREARM_SIDE_TRIM = 14.0
BRACER_LENGTH = 185.0       # along the forearm

# ---------------------------------------------------------------------------
# Purchased-part envelopes (measure your parts; these are datasheet/retail numbers)
# ---------------------------------------------------------------------------
# Waveshare ESP32-S3-Touch-AMOLED-1.75-B (with the stock black case, SKU 31262).
# Waveshare outline drawing: case 51.00 mm dia x 12.10 mm deep (11.70 body + front bezel),
# 43.76 mm front opening. Looking at the screen: PWR / microSD / BOOT on the right rim
# (buttons ~34 deg either side of the SD slot), USB-C on the left rim, MX1.25 SPK/BAT
# sockets + 8-pin header on the back.
BOARD_DIA = 51.00           # cased outer diameter (bare board alone: 48.96)
BOARD_DEPTH = 12.10         # cased depth, glass -> back (bare board alone: 10.40)
ACTIVE_DIA = 44.6           # visible AMOLED area (466 px round)
CASE_BUTTON_ANGLE = 34.0    # PWR / BOOT, either side of the SD slot (from the drawing)
CASE_BUTTON_DEPTH = 7.4     # button centre, measured back from the glass face
CASE_BUTTON_DIA = 3.8
CASE_SD_DEPTH = 3.7         # microSD slot centre, back from the glass face
CASE_SD_SLOT = (13.2, 2.0)  # slot opening length x height on the rim
CASE_USB_DEPTH = 7.0        # USB-C centre, back from the glass face (approx.)
# INIU Pocket Rocket P50 10000 mAh 45 W: 83 x 52 x 26 mm, 160 g
BANK_L, BANK_W, BANK_H = 83.0, 52.0, 26.0

# ---------------------------------------------------------------------------
# Print / fit tolerances
# ---------------------------------------------------------------------------
FIT = 0.4                   # general slip-fit clearance per side
WALL = 3.0                  # bracer shell wall
PIN_BORE = 3.2              # hinge pin: 3 mm steel rod / M3 threaded rod
M3_CLEAR = 3.4
M3_PILOT = 2.6              # M3 self-tapping into plastic
M2_PILOT = 1.8
M2_CLEAR = 2.4
M4_CLEAR = 4.5
M4_NUT_AF = 7.0 + 0.3       # across flats incl. clearance

# ---------------------------------------------------------------------------
# Derived bracer geometry
# ---------------------------------------------------------------------------
WRIST_END_X = -15.0
ELBOW_END_X = WRIST_END_X - BRACER_LENGTH


def ellipse_from_circumference(circ: float, aspect: float) -> tuple[float, float]:
    """Return (semi_width, semi_depth) for an ellipse with given perimeter and width/depth ratio.

    Uses Ramanujan's first approximation, inverted for b.
    """
    k = aspect
    b = circ / (math.pi * (3 * (k + 1) - math.sqrt((3 * k + 1) * (k + 3))))
    return k * b, b


def ellipse_from_width(width: float, aspect: float) -> tuple[float, float]:
    """Return (semi_width, semi_depth) for an ellipse of given full width and width/depth ratio."""
    a = width / 2
    return a, a / aspect


if WRIST_CIRC_IN:
    _wa, _wb = ellipse_from_circumference(WRIST_CIRC_IN * INCH, WRIST_ASPECT)
else:
    _wa, _wb = ellipse_from_width(WRIST_WIDTH, WRIST_ASPECT)
if FOREARM_CIRC_IN:
    _fa, _fb = ellipse_from_circumference(FOREARM_CIRC_IN * INCH, FOREARM_ASPECT)
else:
    _fa, _fb = ellipse_from_width(FOREARM_WIDTH, FOREARM_ASPECT)
# inner (skin + clearance) semi-axes
WRIST_IN = (_wa + COMFORT_CLEARANCE, _wb + COMFORT_CLEARANCE)
ELBOW_IN = (_fa + COMFORT_CLEARANCE - FOREARM_SIDE_TRIM, _fb + COMFORT_CLEARANCE)
WRIST_OUT = (WRIST_IN[0] + WALL, WRIST_IN[1] + WALL)
ELBOW_OUT = (ELBOW_IN[0] + WALL, ELBOW_IN[1] + WALL)


def lerp(a: float, b: float, t: float) -> float:
    return a + (b - a) * t


def section_at(x: float, inner: bool) -> tuple[float, float]:
    """Semi-axes (y, z) of the inner or outer shell surface at forearm station x."""
    t = (x - WRIST_END_X) / (ELBOW_END_X - WRIST_END_X)
    w, e = (WRIST_IN, ELBOW_IN) if inner else (WRIST_OUT, ELBOW_OUT)
    return lerp(w[0], e[0], t), lerp(w[1], e[1], t)


def outer_z_at(x: float, y: float) -> float:
    """Z of the outer dorsal surface at (x, y)."""
    a, b = section_at(x, inner=False)
    return b * math.sqrt(max(0.0, 1 - (y / a) ** 2))


# Hinge (thumb side, -Y) and latch (pinky side, +Y)
KNUCKLE_R = 4.5
KNUCKLE_GAP = 0.8           # radial gap knuckle surface <-> opposite wall
KNUCKLE_COUNT = 5
KNUCKLE_AXIAL_GAP = 0.6
# Snap clasps on the pinky side (no hardware): a flexible tongue on bracer_top carries a
# barbed hook that snaps into a catch on bracer_bottom. Pull the tab outward to open.
CLASP_STATIONS = (0.15, 0.50, 0.85)  # fraction of bracer length from the wrist end
CLASP_W = 18.0              # tongue width along the arm
CLASP_T = 2.6               # tongue thickness (sets the snap force)
CLASP_DROP = 22.0           # how far the tongue reaches below the seam
CLASP_BARB = 2.4            # hook depth (how far the barb hooks into the catch)
CLASP_RAMP = 4.0            # height of the barb's lead-in ramp (longer = easier to close)
CLASP_STANDOFF = 1.5        # keeper face sits this far proud of the shell, so the deep catch
                            # pocket doesn't eat into the shell wall
CLASP_GAP = 0.2

# Streamlined dorsal pod on bracer_top: power bank (slides in from the elbow end,
# closed by a screw-on tail cap) + receiver bay in the tapered nose
# The whole pod sits POD_SETBACK back from the wrist end so its nose stays clear of the
# wrist-link screws / nyloc nuts at pivot A (and leaves room for a nut driver).
POD_SETBACK = 12.0
POD_REAR_X = -182.0 - POD_SETBACK
POD_NOSE_X = -15.0 - POD_SETBACK
POD_HALF_W = 33.0
POD_CROWN_R = 80.0
POD_ROOF = 2.5              # plastic over the bank pocket / dongle lid at their highest corners
CAP_T = 6.0
CAP_SCREW_Y = 29.7
BANK_POCKET_FRONT_X = POD_REAR_X + CAP_T + 3.0 + BANK_L + 1.4   # tongue + bank + slack
# Dock for the PC dongle (ESP32-S3 USB-A stick: LilyGO T-Dongle-S3 58.6x17.9x8.7 or
# M5Stack AtomS3U 53x20x10.3) + a channel for the bank->hand USB-C cable
BAY_X = (BANK_POCKET_FRONT_X + 7.0, POD_NOSE_X - 2.5)
BAY_HALF_W = 12.0
BAY_DEPTH = 11.5            # floor -> lid seat
BAY_LEDGE = 2.0             # end shelves the lid rests on
CABLE_EXIT = (7.0, 16.0)    # nose cable slot (width x height), upright and centred on the nose face
CABLE_TRENCH_L = 15.0       # trench in the dock floor: takes the cable from the pinky-side channel,
                            # under the dongle's front end, to the slot
# Pod planform: the straight sides end at this corner, where the pod starts to slope in to the nose
POD_TAPER_X = POD_NOSE_X - 81.0
POD_TAPER_HALF_W = 17.5     # half width at POD_NOSE_X - 35
POD_PLAN_R = 6.0            # rounding of the planform corners
# Side window for the bank's button, set just behind that corner
WINDOW_L, WINDOW_H = 40.0, 12.0
WINDOW_EDGE_GAP = 1.5       # window's front end <-> start of the slope
DONGLE = (58.6, 20.0, 10.3) # envelope covering both sticks

# Wrist pivots
LINK_INNER_HALF = 15.0      # link side bars occupy |y| in [15, 20]
LUG_T = 5.0
LUG_R = 5.0
LUG_GAP = 0.4
FIXED_LUG_Y = (LINK_INNER_HALF + LUG_T + LUG_GAP, LINK_INNER_HALF + 2 * LUG_T + LUG_GAP)
LINK_LUG_Y = (LINK_INNER_HALF, LINK_INNER_HALF + LUG_T)
LINK_BRIDGE_Z = 16.0        # underside of the link's raised crossbar above the pivot line (the USB-C cable
                            # passes under it)
LINK_BRIDGE_T = 3.5
LINK_RELIEF_Z = 2.8         # side bars reach this far below the pivot line between the lugs
PIVOT_A = (WRIST_END_X - 2.0, WRIST_OUT[1] + 4.5)    # bracer pivot (x, z); 4.5 keeps the link ends clear of the shell crown

# ---------------------------------------------------------------------------
# Hand measurements (EDIT THESE) - inches as measured, converted to mm below
# ---------------------------------------------------------------------------
IN = 25.4
HAND_LENGTH_IN = 4.2        # wrist crease -> base of the middle/ring fingers (palm side)
HAND_WIDTH_IN = 3.2         # across the knuckles
# digit lengths (palm-side creases): (tip, middle, bottom); thumb has (tip, bottom)
DIGITS_IN = {
    "pinky": (1.0, 0.7, 0.8),
    "ring": (1.1, 0.9, 0.9),
    "middle": (1.0, 0.9, 1.0),
    "index": (1.1, 0.8, 0.9),
    "thumb": (1.2, 0.9),
}
HAND_LENGTH = HAND_LENGTH_IN * IN
HAND_WIDTH = HAND_WIDTH_IN * IN
MCP_BACK = 20.0             # knuckle (MCP joint) sits this far behind the palm-side finger crease
# typical stagger of each finger's base crease / knuckle relative to the middle finger (mm)
CREASE_OFFSET = {"index": -6.0, "middle": 0.0, "ring": -2.0, "pinky": -14.0}
KNUCKLE_OFFSET = {"index": -3.0, "middle": 0.0, "ring": -2.0, "pinky": -9.0}
WRIST_CREASE_X = 0.0        # global X of the wrist crease

# ---------------------------------------------------------------------------
# Hand module - LOCAL frame: origin on the back-of-hand skin line under the jewel
# centre, +X to the fingers, +Z up. The plate is a curved armour shell that wraps the
# back of the hand (cylinder about X); the display is set in it like a jewel.
# ---------------------------------------------------------------------------
HAND_R = 85.0               # curvature across the back of the hand
HAND_T = 3.5                # armour plate thickness
HAND_ORIGIN = (34.5, 0.0, 25.0)                # local origin in the global frame
WRIST_LOCAL_X = WRIST_CREASE_X - HAND_ORIGIN[0]
PLATE_REAR_X = WRIST_LOCAL_X + 3.0

JEWEL_X = 0.0
JEWEL_BASE_R = 31.5         # setting radius where it meets the plate
JEWEL_TOP_R = 30.0          # setting radius at the top (before the facet chamfer)
JEWEL_TOP_Z = 22.0          # top face height above the skin line
JEWEL_TOP_T = 1.6           # lip that holds the display glass
JEWEL_CHAMFER = 1.8
PRONG_ANGLES = (60.0, 105.0, 150.0, -60.0, -105.0, -150.0)   # clear of the case's side openings
PRONG_R = 1.8
DISPLAY_WINDOW_DIA = ACTIVE_DIA + 1.0
SEAT_ID = BOARD_DIA + 2 * FIT
BACKPLATE_R = 30.0
BACKPLATE_T = 1.8
BACKPLATE_SCREW_R = 28.7
RETAINER_FINGER_H = 0.0     # backplate fingers end at the case back (+ = more preload)
# Side access in the setting for the case's buttons / microSD (the screen's right edge faces +X,
# toward the fingers; USB-C faces the wrist cable port)
SIDE_ACCESS_ANGLE = 0.0
SIDE_ACCESS_WALL = 1.2      # wall left around the buttons / SD slot so a fingertip reaches them
SIDE_BUTTON_HOLE = 6.0

HAND_LUG_AXIS = (-31.0, 7.5)                   # wrist pivot, local (x, z)
PIVOT_B = (HAND_ORIGIN[0] + HAND_LUG_AXIS[0], HAND_ORIGIN[2] + HAND_LUG_AXIS[1])
LINK_LEN = math.hypot(PIVOT_B[0] - PIVOT_A[0], PIVOT_B[1] - PIVOT_A[1])
LINK_PITCH_DEG = math.degrees(math.atan2(-(PIVOT_B[1] - PIVOT_A[1]), PIVOT_B[0] - PIVOT_A[0]))

# Physical push-to-talk button (7 mm panel-mount momentary) in the jewel setting,
# wired to GPIO16 on the board's 8-pin header; GPIO wire slot for expansion leads
BUTTON_HOLE = 7.0
BUTTON_ANGLE = -90.0        # thumb side of the setting
BUTTON_Z = 4.5
GPIO_SLOT_ANGLE = 225.0
GPIO_SLOT = (11.0, 3.4)     # fits a 1x4 Dupont housing

# ---------------------------------------------------------------------------
# Finger + thumb armour (articulated, clip-on, no fabric)
# Each digit: swivel yoke (splay) -> segments hinged at the knuckle joints.
# ---------------------------------------------------------------------------
SPLAY_R = 4.5
YOKE_REACH = SPLAY_R + 3.0  # splay pivot -> first flex hinge (sits over the knuckle)
FINGER_GAP = 3.0            # hinge axis -> plate edge
FINGER_KN_R = 2.6
FINGER_PIN = 2.0            # 1.75 mm filament as hinge pin
FINGER_T = 2.2
FINGER_RING_W = 5.0
FINGER_RING_T = 1.6
# Slide-on finger rings (replace the old per-joint shields). Each ring is a closed band
# around the base phalanx with a pair of hinge ears on its crown. A separate dorsal link pins
# into the yoke at the knuckle and into those ears at the ring (same hinge at both ends), so
# the ring can tilt to stay square to the finger as it curls.
RING_BAND_W = 7.0           # ring width along the finger
RING_BAND_T = 2.0           # ring wall
RING_CLEAR = 1.4            # radial slip clearance over the finger (+1 mm 2026-12-21: rings were too tight)
RING_PAST_CREASE = 0.4      # ring centre sits this fraction of the base phalanx past the palm crease
RING_STRAP_W = 5.6          # link width (sits between the 6.4 mm hinge ears at both ends)
RING_HINGE_GAP = 0.6        # link knuckle <-> ring band at the ring-end hinge
RING_EDGE_R = 0.95          # comfort-fit rounding of the ring's edges (< RING_BAND_T / 2)
LINK_EDGE = 0.5             # chamfer on the link's side edges (it prints lying on its side)
KNUCKLE_LIFT = 1.5          # knuckles stand a little proud of the back-of-hand line
FINGER_SPACING = HAND_WIDTH / 4.0
FINGER_Y = {"index": -1.5 * FINGER_SPACING, "middle": -0.5 * FINGER_SPACING,
            "ring": 0.5 * FINGER_SPACING, "pinky": 1.5 * FINGER_SPACING}
# finger radius per segment (base, middle, tip) - tune to your finger thickness
FINGER_R = {"index": (9.3, 8.6, 7.8), "middle": (9.6, 8.9, 8.0),
            "ring": (9.1, 8.5, 7.7), "pinky": (8.1, 7.6, 7.0), "thumb": (10.5, 9.5)}
# splay shown in the assembly (deg, + = toward the pinky side)
FINGER_SPLAY_DEG = {"index": -9.0, "middle": -3.0, "ring": 3.0, "pinky": 9.0, "thumb": -6.0}
FINGER_NAMES = ("index", "middle", "ring", "pinky")

# Thumb mount on the thumb-side edge of the plate (local frame)
THUMB_PIVOT = (WRIST_LOCAL_X + 45.0, -HAND_WIDTH / 2 - 3.0)   # (x, y) of the splay pivot
THUMB_YAW = -42.0           # thumb direction in plan view (deg from +X, toward the thumb side)
THUMB_ROLL = 55.0           # roll about the thumb axis so the nail faces outward/up
THUMB_DROP = 3.0            # pivot height below the plate's outer edge
THUMB_MCP_EXTRA = 8.0       # MCP joint -> palm crease, added to the thumb's base segment


def mcp_x_local(name: str) -> float:
    """Local X of a finger's knuckle (MCP) joint."""
    return WRIST_LOCAL_X + HAND_LENGTH - MCP_BACK + KNUCKLE_OFFSET[name]


def digit_joint_spacings(name: str):
    """Hinge-to-hinge lengths of each armour segment (mm), base first."""
    if name == "thumb":
        tip, bottom = DIGITS_IN["thumb"]
        return [bottom * IN + THUMB_MCP_EXTRA, tip * IN]
    tip, mid, bottom = DIGITS_IN[name]
    prox = MCP_BACK + CREASE_OFFSET[name] - KNUCKLE_OFFSET[name] + bottom * IN
    return [prox, mid * IN, tip * IN]


def splay_pivot_x(name: str) -> float:
    return mcp_x_local(name) - YOKE_REACH


def plate_front_x(name: str) -> float:
    return splay_pivot_x(name) - SPLAY_R - 1.0


# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------
def ellipse_face(x: float, semi_y: float, semi_z: float):
    return Plane.YZ.offset(x) * Ellipse(semi_y, semi_z)


def arm_loft(inner: bool, extend: float = 0.0):
    """Tapered elliptical solid of the inner or outer shell surface.

    `extend` grows the solid past both ends (used for clean boolean cuts).
    """
    x0, x1 = WRIST_END_X + extend, ELBOW_END_X - extend
    a0, b0 = section_at(x0, inner)
    a1, b1 = section_at(x1, inner)
    return loft([ellipse_face(x0, a0, b0), ellipse_face(x1, a1, b1)])


def arm_cavity():
    """Space the forearm/wrist occupies: tapered loft plus a straight wrist
    extension past the wrist end so lugs never hang into the wrist."""
    cav = arm_loft(inner=True, extend=2.0)
    a, b = WRIST_IN
    wrist_ext = Plane.YZ.offset(WRIST_END_X) * extrude(Ellipse(a, b), amount=30.0)
    return cav + wrist_ext


def cyl_between(p0, p1, r: float):
    """Cylinder from point p0 to p1 (3-tuples)."""
    dx, dy, dz = (p1[i] - p0[i] for i in range(3))
    length = math.sqrt(dx * dx + dy * dy + dz * dz)
    plane = Plane(origin=p0, z_dir=(dx, dy, dz))
    return plane * Cylinder(r, length, align=(Align.CENTER, Align.CENTER, Align.MIN))


def lug(axis_x: float, axis_z: float, y_range: tuple[float, float], base_dx: float,
        base_z0: float, hole: float = M3_CLEAR):
    """Pivot lug plate in the XZ plane, extruded over y_range.

    Rounded around the pivot axis; extends by base_dx in X (sign = direction)
    toward its parent body and down to base_z0.
    """
    y0, y1 = y_range
    t = y1 - y0
    yc = (y0 + y1) / 2
    round_end = Pos(axis_x, yc, axis_z) * Rot(90, 0, 0) * Cylinder(LUG_R, t)
    xa, xb = sorted((axis_x, axis_x + base_dx))
    z_top = axis_z + LUG_R
    body = Pos((xa + xb) / 2, yc, (base_z0 + z_top) / 2) * Box(xb - xa, t, z_top - base_z0)
    hole_c = Pos(axis_x, yc, axis_z) * Rot(90, 0, 0) * Cylinder(hole / 2, t + 2)
    # body only on the parent side of the axis below the axis; round end caps it
    return (round_end + body) - hole_c


# ---------------------------------------------------------------------------
# Bracer
# ---------------------------------------------------------------------------
def _hinge_axis_points():
    xs = (WRIST_END_X, ELBOW_END_X)
    pts = []
    for x in xs:
        a, _ = section_at(x, inner=False)
        pts.append((x, -(a + KNUCKLE_GAP + KNUCKLE_R), 0.0))
    return pts


def _knuckles(owner: str):
    """Hinge knuckles + webs for 'top' (even segments) or 'bottom' (odd segments)."""
    (x0, y0, _), (x1, y1, _) = _hinge_axis_points()
    total = math.hypot(x1 - x0, y1 - y0)
    ux, uy = (x1 - x0) / total, (y1 - y0) / total
    seg = (total - (KNUCKLE_COUNT - 1) * KNUCKLE_AXIAL_GAP) / KNUCKLE_COUNT
    parts = None
    for i in range(KNUCKLE_COUNT):
        mine = (i % 2 == 0) if owner == "top" else (i % 2 == 1)
        if not mine:
            continue
        s0 = i * (seg + KNUCKLE_AXIAL_GAP)
        s1 = s0 + seg
        p0 = (x0 + ux * s0, y0 + uy * s0, 0.0)
        p1 = (x0 + ux * s1, y0 + uy * s1, 0.0)
        k = cyl_between(p0, p1, KNUCKLE_R)
        # web from knuckle toward the shell wall (+Y), above (top) or below (bottom) the seam
        mid = ((p0[0] + p1[0]) / 2, (p0[1] + p1[1]) / 2)
        web_w = KNUCKLE_R + KNUCKLE_GAP + 2.5
        zc = KNUCKLE_R / 2 if owner == "top" else -KNUCKLE_R / 2
        # orient the web frame so local +X points toward the fingers (+X) -> local +Y = global +Y
        ang = math.degrees(math.atan2(-uy, -ux))
        web = Pos(mid[0], mid[1], zc) * Rot(0, 0, ang) * Pos(0, web_w / 2, 0) * Box(seg, web_w, KNUCKLE_R)
        piece = k + web
        parts = piece if parts is None else parts + piece
    return parts


def _hinge_bore():
    (x0, y0, _), (x1, y1, _) = _hinge_axis_points()
    ux, uy = x1 - x0, y1 - y0
    n = math.hypot(ux, uy)
    ux, uy = ux / n, uy / n
    p0 = (x0 - ux * 5, y0 - uy * 5, 0.0)
    p1 = (x1 + ux * 5, y1 + uy * 5, 0.0)
    return cyl_between(p0, p1, PIN_BORE / 2)


def _clasps(owner: str):
    """Returns (solids to add, solids to cut) for the snap clasps on the +Y (pinky) side."""
    add, cut = None, None
    for f in CLASP_STATIONS:
        x = WRIST_END_X - f * BRACER_LENGTH
        a, _ = section_at(x, inner=False)
        face = a + 0.6 + CLASP_STANDOFF      # keeper face / tongue inner face reference
        t_in = face + CLASP_GAP              # tongue inner face
        t_out = t_in + CLASP_T
        zb = -CLASP_DROP
        barb_lo, barb_hi = zb + 2.0, zb + 2.0 + CLASP_RAMP
        if owner == "top":
            # root boss above the seam, tongue hanging down outside the bottom shell
            boss = Pos(x, (a - 4.0 + t_out) / 2, 3.5) * Box(CLASP_W + 4.0, t_out - (a - 4.0), 7.0)
            tongue = Pos(x, (t_in + t_out) / 2, (zb + 1.0) / 2) * Box(CLASP_W, CLASP_T, 1.0 - zb)
            # barb: flat retaining top, ramped bottom so it cams outward when closing
            barb_face = Plane.YZ.offset(x) * Polygon((t_in, barb_lo), (t_in, barb_hi),
                                                     (t_in - CLASP_BARB, barb_hi), align=None)
            barb = extrude(barb_face, amount=CLASP_W / 2, both=True)
            # pull tab
            tab = Pos(x, (t_out + t_out + 3.0) / 2, zb + 1.0) * Box(CLASP_W, 3.0, 2.0)
            piece = boss + tongue + barb + tab
            add = piece if add is None else add + piece
        else:
            # keeper block, deep enough to fuse to the curving shell over its whole height
            y_in = a - 14.0
            keeper = Pos(x, (y_in + face) / 2, (zb - 2.0) / 2) * Box(CLASP_W + 4.0, face - y_in, -zb)
            add = keeper if add is None else add + keeper
            # catch pocket: the barb drops in and its flat top hooks under the pocket's roof
            d = CLASP_BARB + 0.4
            z0, z1 = barb_lo - 0.5, barb_hi + 0.4
            rec = Pos(x, face - d / 2 + 0.5, (z0 + z1) / 2) * Box(CLASP_W + 1.0, d + 1.0, z1 - z0)
            cut = rec if cut is None else cut + rec
    return add, cut


def _half_shell(owner: str):
    shell = arm_loft(inner=False) - arm_loft(inner=True, extend=2.0)
    big = 400.0
    if owner == "top":
        keep = Pos(0, 0, big / 2) * Box(big * 2, big, big)
    else:
        keep = Pos(0, 0, -big / 2) * Box(big * 2, big, big)
    return shell & keep


def _pod_outer():
    """Streamlined dorsal pod: tapered planform, swept side profile, crowned top."""
    plan = _planform_prism([(POD_REAR_X, -POD_HALF_W), (POD_TAPER_X, -POD_HALF_W), (POD_NOSE_X - 35.0, -POD_TAPER_HALF_W),
                            (POD_NOSE_X, -14.0), (POD_NOSE_X, 14.0), (POD_NOSE_X - 35.0, POD_TAPER_HALF_W),
                            (POD_TAPER_X, POD_HALF_W), (POD_REAR_X, POD_HALF_W)],
                           POD_PLAN_R, z0=0.0, h=pod_top_z() + 5.0)
    top, nose = pod_top_z(), pod_nose_z()
    shoulder_x = BANK_POCKET_FRONT_X + 3.0   # the roof stays full height over the whole bank
    side_pts = [(POD_REAR_X, 0.0), (POD_REAR_X, top - 9.0), (POD_REAR_X + 9.0, top),
                (shoulder_x, top), (POD_NOSE_X - 40.0, (top + nose) / 2 + 2.0), (POD_NOSE_X, nose), (POD_NOSE_X, 0.0)]
    side_face = Plane.XZ * Polygon(*side_pts, align=None)
    side = extrude(side_face, amount=60.0, both=True)
    crown = Pos(0, 0, pod_top_z() - POD_CROWN_R) * Rot(0, 90, 0) * Cylinder(POD_CROWN_R, 400)
    return plan & side & crown


def window_front_x() -> float:
    """Front end of the bank-button window: WINDOW_EDGE_GAP behind where the slope starts."""
    turn = math.atan2(POD_HALF_W - POD_TAPER_HALF_W, (POD_NOSE_X - 35.0) - POD_TAPER_X)
    flat_end = POD_TAPER_X - POD_PLAN_R * math.tan(turn / 2)   # where the corner rounding begins
    return flat_end - WINDOW_EDGE_GAP


def bank_floor_z() -> float:
    xs = [POD_REAR_X + CAP_T + i * (BANK_POCKET_FRONT_X - POD_REAR_X - CAP_T) / 8 for i in range(9)]
    return max(outer_z_at(x, 0) for x in xs) + 2.0


def bay_floor_z() -> float:
    return max(outer_z_at(BAY_X[0], 0), outer_z_at(BAY_X[1], 0)) + 1.5


def cable_exit_z() -> float:
    """Height of the cable slot's centre: the middle of the nose face."""
    return (outer_z_at(POD_NOSE_X, 0) + pod_nose_z()) / 2


def _crown_sag(y: float) -> float:
    return POD_CROWN_R - math.sqrt(POD_CROWN_R ** 2 - y ** 2)


def pod_top_z() -> float:
    """Pod roof height: tall enough to cover the bank pocket (it follows the shell, so a
    bigger arm lifts the pocket and the roof with it)."""
    pocket_top = bank_floor_z() + BANK_H + 0.8
    return pocket_top + _crown_sag(BANK_W / 2 + 0.4) + POD_ROOF


def pod_nose_z() -> float:
    """Pod height at the nose: clears the dongle lid seat with a lid of real thickness."""
    return bay_floor_z() + BAY_DEPTH + _crown_sag(BAY_HALF_W) + POD_ROOF + 1.0


def _dorsal_pod():
    """Pod body (without the tail cap). Bank slides in from the elbow end; its ports face
    the dongle dock in the nose; one USB-C cable runs beside the dongle and out of the nose."""
    outer = _pod_outer()
    body = outer - (Pos(POD_REAR_X - 50.0 + CAP_T, 0, 0) * Box(100.0, 200.0, 400.0))   # remove the cap slab
    floor = bank_floor_z()
    half_w = BANK_W / 2 + 0.4
    pocket_h = BANK_H + 0.8
    # bank pocket, open at the rear
    x0, x1 = POD_REAR_X - 1.0, BANK_POCKET_FRONT_X
    body -= Pos((x0 + x1) / 2, 0, floor + pocket_h / 2) * Box(x1 - x0, 2 * half_w, pocket_h)
    # port window from the bank into the bay
    body -= Pos(x1 + 5.0, 0, floor + 2.0 + 11.0) * Box(14.0, 40.0, 22.0)
    # dongle dock: lower cavity (between the end shelves) + lid opening above
    bf = bay_floor_z()
    seat = bf + BAY_DEPTH
    x0, x1 = BAY_X
    cx = (x0 + x1) / 2
    body -= Pos(cx, 0, (bf + seat) / 2) * Box(x1 - x0 - 2 * BAY_LEDGE, 2 * BAY_HALF_W, seat - bf)
    body -= Pos(cx, 0, (seat + 100.0) / 2) * Box(x1 - x0, 2 * BAY_HALF_W, 100.0 - seat)
    # snap grooves for the lid
    for s in (-1, 1):
        body -= Pos(cx, s * BAY_HALF_W, seat + 1.4) * Rot(0, 90, 0) * Cylinder(0.75, 12.0)
    # cable exit: upright slot in the middle of the nose face
    ew, eh = CABLE_EXIT
    ez = cable_exit_z()
    body -= Pos(POD_NOSE_X - 2.0, 0, ez) * Box(12.0, ew, eh)
    # floor trench from the pinky-side channel to the slot, passing under the dongle
    tx1, tz0 = BAY_X[1] - BAY_LEDGE, ez - eh / 2
    body -= Pos(tx1 - CABLE_TRENCH_L / 2, (BAY_HALF_W - ew / 2) / 2, (tz0 + bf + 1.0) / 2) * Box(
        CABLE_TRENCH_L, BAY_HALF_W + ew / 2, bf + 1.0 - tz0)
    # side window (pinky side) for the bank's button / indicator
    wz = floor + 14.0
    wx = window_front_x() - WINDOW_L / 2
    straight = WINDOW_L - WINDOW_H
    win = Pos(wx, POD_HALF_W, wz) * Box(straight, 30.0, WINDOW_H)
    for dx in (-straight / 2, straight / 2):
        win += Pos(wx + dx, POD_HALF_W, wz) * Rot(90, 0, 0) * Cylinder(WINDOW_H / 2, 30.0)
    body -= win
    # tail-cap screw pilots (M3 self-tapping, along X)
    for s in (-1, 1):
        body -= Pos(POD_REAR_X + CAP_T - 1.0, s * CAP_SCREW_Y, floor + 13.0) * Rot(0, 90, 0) * Cylinder(
            M3_PILOT / 2, 14.0, align=(Align.CENTER, Align.CENTER, Align.MIN))
    return body


def make_pod_tail_cap():
    """Screw-on cap closing the pod's rear (elbow end) - remove it to slide the bank out."""
    floor = bank_floor_z()
    slab = _pod_outer() & (Pos(POD_REAR_X + CAP_T / 2, 0, 100.0) * Box(CAP_T, 200.0, 200.0))
    half_w = BANK_W / 2 + 0.4 - 0.3
    tongue = Pos(POD_REAR_X + CAP_T + 1.5, 0, floor + (BANK_H + 0.8) / 2) * Box(3.0, 2 * half_w, BANK_H + 0.8 - 0.6)
    cap = slab + tongue
    cap -= arm_cavity()
    cap -= arm_loft(inner=False, extend=2.0)   # sit on the shell surface, not inside its wall
    for s in (-1, 1):
        h = Pos(POD_REAR_X - 1.0, s * CAP_SCREW_Y, floor + 13.0) * Rot(0, 90, 0) * Cylinder(
            M3_CLEAR / 2, CAP_T + 2.0, align=(Align.CENTER, Align.CENTER, Align.MIN))
        cb = Pos(POD_REAR_X - 1.0, s * CAP_SCREW_Y, floor + 13.0) * Rot(0, 90, 0) * Cylinder(
            3.2, 1.0 + 3.0, align=(Align.CENTER, Align.CENTER, Align.MIN))
        cap -= h + cb
    # finger grip groove
    cap -= Pos(POD_REAR_X, 0, pod_top_z() - 14.0) * Box(3.0, 30.0, 4.0)
    return cap


def make_bay_cap():
    """Snap-on lid over the dongle dock; its top follows the pod's crown and nose sweep."""
    bf = bay_floor_z()
    seat = bf + BAY_DEPTH
    x0, x1 = BAY_X
    cx = (x0 + x1) / 2
    c = 0.25
    footprint = Pos(cx, 0, (seat + 100.0) / 2) * Box(x1 - x0 - 2 * c, 2 * (BAY_HALF_W - c), 100.0 - seat)
    outer = _pod_outer()
    lid = outer & footprint
    hollow = (Pos(0, 0, -2.5) * outer) & (Pos(cx, 0, (seat - 1.0 + 100.0) / 2) * Box(
        x1 - x0 - 2 * c - 2 * BAY_LEDGE, 2 * (BAY_HALF_W - c - 2.0), 100.0 - seat + 1.0))
    lid -= hollow
    for s_ in (-1, 1):
        lid += Pos(cx, s_ * (BAY_HALF_W - c), seat + 1.4) * Rot(0, 90, 0) * Cylinder(0.6, 10.0)
    # pry slot in the nose-end face: lever the lid up with a fingernail
    lid -= Pos(x1 - c - 0.6, 0, seat + 1.5) * Box(1.2 + 0.2, 10.0, 3.0)
    return lid


def make_bracer_top():
    body = _half_shell("top")
    body += _knuckles("top")
    clasp, _ = _clasps("top")
    body += clasp
    body += _dorsal_pod()
    # wrist pivot lugs (fixed side), both sides of the link
    ax, az = PIVOT_A
    for s in (-1, 1):
        yr = tuple(sorted((s * FIXED_LUG_Y[0], s * FIXED_LUG_Y[1])))
        body += lug(ax, az, yr, base_dx=-22.0, base_z0=outer_z_at(ax - 10, 25.0) - 6.0)
    # clean-up: nothing may intrude into the arm, ears/hinge cut, pin bore
    body -= arm_cavity()
    body -= _hinge_bore()
    return body


def make_bracer_bottom():
    body = _half_shell("bottom")
    body += _knuckles("bottom")
    clasp, clasp_cut = _clasps("bottom")
    body += clasp
    body -= arm_cavity()
    body -= clasp_cut
    body -= _hinge_bore()
    return body


# ---------------------------------------------------------------------------
# Wrist link (LOCAL frame: pivot A at origin, pivot B at (+LINK_LEN, 0, 0))
# ---------------------------------------------------------------------------
def make_wrist_link():
    """Two side bars joined by a raised crossbar (an arch), so the USB-C cable runs underneath
    and doesn't jam against the link as the wrist bends. The arch's legs flare at 45 deg or
    steeper, so it prints upside down (crossbar on the bed). The crossbar sits toward the pod
    so the jewel setting has room to tip back under it when the hand bends up."""
    L = LINK_LEN
    k = LUG_R * math.sqrt(0.5)                    # 45 deg tangent point on the bracer-end lug
    z_neck = LINK_BRIDGE_Z - 2.0                  # legs are straight above this
    xa = 3.0                                      # crossbar edges: pod side, hand side
    xb = (L - 2.0) - (z_neck - 4.5)               # 45 deg from the top of the hand-end lug
    z_top = LINK_BRIDGE_Z + LINK_BRIDGE_T
    link = None
    for s in (-1, 1):
        y0, y1 = sorted((s * LINK_LUG_Y[0], s * LINK_LUG_Y[1]))
        t, yc = y1 - y0, (y0 + y1) / 2
        # underside relieved between the lugs so it clears the bracer when the hand bends down
        bar = Pos(L / 2, yc, (LUG_R - LINK_RELIEF_Z) / 2) * Box(L, t, LUG_R + LINK_RELIEF_Z)
        bar += Pos(0, yc, 0) * Rot(90, 0, 0) * Cylinder(LUG_R, t)
        bar += Pos(L, yc, 0) * Rot(90, 0, 0) * Cylinder(LUG_R, t)
        leg = Polygon((-k, k), (xa, z_neck), (xa, z_top), (xb, z_top), (xb, z_neck), (L - 2.0, 4.5),
                      (L, 0), (0, 0), align=None)
        bar += Pos(0, yc, 0) * extrude(Plane.XZ * leg, amount=t / 2, both=True)
        for px in (0, L):
            bar -= Pos(px, yc, 0) * Rot(90, 0, 0) * Cylinder(M3_CLEAR / 2, t + 2)
        link = bar if link is None else link + bar
    bridge = Pos((xa + xb) / 2, 0, LINK_BRIDGE_Z + LINK_BRIDGE_T / 2) * Box(
        xb - xa, 2 * LINK_LUG_Y[0] + 1.0, LINK_BRIDGE_T)
    link += bridge
    return link


# ---------------------------------------------------------------------------
# Hand armour + jewel setting
# ---------------------------------------------------------------------------
def _hand_band(r_in: float, r_out: float, z_lift: float = 0.0, length: float = 260.0):
    """Curved band between two coaxial cylinders about X (skin line at z = z_lift)."""
    c = Pos(0, 0, z_lift - r_in)
    return c * Rot(0, 90, 0) * (Cylinder(r_out, length) - Cylinder(r_in, length + 2))


def _below_skin(z_lift: float = 0.0):
    """Solid occupied by the hand (everything under the skin line)."""
    return Pos(0, 0, z_lift - HAND_R) * Rot(0, 90, 0) * Cylinder(HAND_R, 400)


def skin_z(y: float) -> float:
    return -HAND_R + math.sqrt(HAND_R ** 2 - y ** 2)


def _planform_prism(pts, fillet_r: float, z0: float = -60.0, h: float = 120.0):
    face = Polygon(*pts, align=None)
    face = fillet(face.vertices(), radius=fillet_r)
    return Pos(0, 0, z0) * extrude(face, amount=h)


def _jewel_r_at(z: float) -> float:
    z0 = -3.0
    return JEWEL_BASE_R + (JEWEL_TOP_R - JEWEL_BASE_R) * (z - z0) / (JEWEL_TOP_Z - z0)


def _backplate_region(shrink: float = 0.0):
    disc = Pos(JEWEL_X, 0, -20) * Cylinder(BACKPLATE_R - shrink, 40, align=(Align.CENTER, Align.CENTER, Align.MIN))
    return disc & _hand_band(HAND_R, HAND_R + BACKPLATE_T)


def hand_outline():
    """Plan-view outline: tapered toward the wrist, front edge stepped to follow the knuckle arc."""
    half = HAND_WIDTH / 2 + 1.0
    s = FINGER_SPACING
    pts = [(PLATE_REAR_X, -27.0), (-8.0, -half)]
    bands = [("index", -2 * s, -s), ("middle", -s, 0.0), ("ring", 0.0, s), ("pinky", s, 2 * s)]
    for name, y0, y1 in bands:
        fx = plate_front_x(name)
        y0 = max(y0, -half)
        y1 = min(y1, half)
        pts.append((fx, y0 + (0.0 if name == "index" else 1.2)))
        pts.append((fx, y1 - (0.0 if name == "pinky" else 1.2)))
    pts += [(-8.0, half), (PLATE_REAR_X, 27.0)]
    return pts


def digit_mount_location(name: str):
    """Frame of a digit's splay pivot (no splay applied): origin on the knuckle line,
    +X along the digit, +Z dorsal. Expressed in the hand-local frame."""
    if name == "thumb":
        x, y = THUMB_PIVOT
        z = skin_z(y) + 3.5
        return Pos(x, y, z) * Rot(0, 0, THUMB_YAW) * Rot(THUMB_ROLL, 0, 0)
    y = FINGER_Y[name]
    return Pos(splay_pivot_x(name), y, skin_z(y) + KNUCKLE_LIFT)


def digit_pose(name: str):
    """Mount frame with the display splay applied (used for the assembly)."""
    return digit_mount_location(name) * Rot(0, 0, FINGER_SPLAY_DEG[name])


def _digit_tab_local():
    """Splay tab in digit-local coordinates (fused into the hand shell)."""
    back = SPLAY_R + 4.0
    tab = Pos(-back / 2, 0, 1.5) * Box(back, 2 * SPLAY_R, 3.0)
    tab += Cylinder(SPLAY_R, 3.0, align=(Align.CENTER, Align.CENTER, Align.MIN))
    return tab


def _splay_pin_local():
    return Pos(0, 0, -6.0) * Cylinder(FINGER_PIN / 2, 20.0, align=(Align.CENTER, Align.CENTER, Align.MIN))


def make_hand_shell():
    plate = _hand_band(HAND_R, HAND_R + HAND_T) & _planform_prism(hand_outline(), 1.0)

    # --- jewel setting: tapered collar, faceted top edge, claw prongs, bezel groove
    h = JEWEL_TOP_Z + 3.0
    jewel = Pos(JEWEL_X, 0, -3.0) * Cone(JEWEL_BASE_R, JEWEL_TOP_R, h, align=(Align.CENTER, Align.CENTER, Align.MIN))
    jewel = chamfer(jewel.edges().group_by(Axis.Z)[-1], JEWEL_CHAMFER)
    gz = JEWEL_TOP_Z - 5.0
    groove = Pos(JEWEL_X, 0, gz) * (Cylinder(JEWEL_BASE_R + 2, 0.9) - Cylinder(_jewel_r_at(gz) - 0.6, 2.0))
    jewel -= groove
    body = plate + jewel
    for deg in PRONG_ANGLES:
        a = math.radians(deg)
        r = JEWEL_TOP_R - 0.6
        px, py = JEWEL_X + r * math.cos(a), r * math.sin(a)
        prong = Pos(px, py, JEWEL_TOP_Z - 9.0) * Cylinder(PRONG_R, 9.6, align=(Align.CENTER, Align.CENTER, Align.MIN))
        prong += Pos(px, py, JEWEL_TOP_Z + 0.6) * Sphere(PRONG_R)
        body += prong

    # --- wrist pivot lugs
    ax, az = HAND_LUG_AXIS
    for s in (-1, 1):
        yr = tuple(sorted((s * FIXED_LUG_Y[0], s * FIXED_LUG_Y[1])))
        body += lug(ax, az, yr, base_dx=+6.0, base_z0=-1.0)

    # --- splay tabs for the four fingers
    pins = None
    for name in FINGER_NAMES:
        loc = digit_mount_location(name)
        body += loc * _digit_tab_local()
        p = loc * _splay_pin_local()
        pins = p if pins is None else pins + p

    # ================= cuts =================
    body -= _below_skin()
    body -= pins
    # swing clearance for the wrist link's hand-end lugs (the setting base reaches them)
    for sgn in (-1, 1):
        y0, y1 = sorted((sgn * (LINK_LUG_Y[0] - LUG_GAP), sgn * (LINK_LUG_Y[1] + LUG_GAP / 2)))
        body -= cyl_between((ax, y0, az), (ax, y1, az), LUG_R + 1.0)
    zt = JEWEL_TOP_Z - JEWEL_TOP_T
    body -= Pos(JEWEL_X, 0, -10) * Cylinder(SEAT_ID / 2, zt + 10, align=(Align.CENTER, Align.CENTER, Align.MIN))
    body -= Pos(JEWEL_X, 0, zt - 1) * Cylinder(DISPLAY_WINDOW_DIA / 2, JEWEL_TOP_T + 3, align=(Align.CENTER, Align.CENTER, Align.MIN))
    facet = Pos(JEWEL_X, 0, JEWEL_TOP_Z - 1.0) * Cone(DISPLAY_WINDOW_DIA / 2, DISPLAY_WINDOW_DIA / 2 + 2.0, 1.01,
                                                       align=(Align.CENTER, Align.CENTER, Align.MIN))
    body -= facet
    body -= _backplate_region()
    for k in range(4):
        a = math.radians(45 + 90 * k)
        body -= Pos(JEWEL_X + BACKPLATE_SCREW_R * math.cos(a), BACKPLATE_SCREW_R * math.sin(a), -2) * Cylinder(
            M2_PILOT / 2, 9.0, align=(Align.CENTER, Align.CENTER, Align.MIN))
    # USB-C cable port toward the wrist (fits a right-angle or straight plug); it reaches up
    # to the case's USB-C socket on the rim
    usb_z = zt - CASE_USB_DEPTH
    port_z0, port_z1 = 2.5, usb_z + 5.0
    body -= Pos(JEWEL_X - JEWEL_BASE_R + 2.0, 0, (port_z0 + port_z1) / 2) * Box(14.0, 14.0, port_z1 - port_z0)
    # --- access to the case's PWR / BOOT buttons and microSD slot (+X side of the setting).
    # Outside pockets thin the wall to SIDE_ACCESS_WALL so a fingertip / nail reaches through.
    r_in = SEAT_ID / 2
    r_pocket = r_in + SIDE_ACCESS_WALL
    btn_z = zt - CASE_BUTTON_DEPTH
    for sgn in (-1, 1):
        a = math.radians(SIDE_ACCESS_ANGLE + sgn * CASE_BUTTON_ANGLE)
        ca, sa = math.cos(a), math.sin(a)
        body -= cyl_between((JEWEL_X + (r_in - 1.0) * ca, (r_in - 1.0) * sa, btn_z),
                            (JEWEL_X + (JEWEL_BASE_R + 3.0) * ca, (JEWEL_BASE_R + 3.0) * sa, btn_z),
                            SIDE_BUTTON_HOLE / 2)
        body -= cyl_between((JEWEL_X + r_pocket * ca, r_pocket * sa, btn_z),
                            (JEWEL_X + (JEWEL_BASE_R + 3.0) * ca, (JEWEL_BASE_R + 3.0) * sa, btn_z), 5.0)
    sd_z = zt - CASE_SD_DEPTH
    sa0 = SIDE_ACCESS_ANGLE
    sd_len, sd_h = CASE_SD_SLOT
    span = JEWEL_BASE_R + 4.0 - (r_in - 1.0)
    body -= Rot(0, 0, sa0) * Pos(JEWEL_X + r_in - 1.0 + span / 2, 0, sd_z) * Box(span, sd_len + 1.8, sd_h + 1.0)
    span = JEWEL_BASE_R + 4.0 - r_pocket
    body -= Rot(0, 0, sa0) * Pos(JEWEL_X + r_pocket + span / 2, 0, sd_z - 0.5) * Box(span, sd_len + 6.0, sd_h + 5.0)
    # speaker vents on the pinky side of the setting
    for k in range(8):
        a = math.radians(62 + k * 8)
        p0 = (JEWEL_X + (SEAT_ID / 2 - 1) * math.cos(a), (SEAT_ID / 2 - 1) * math.sin(a), 6.0)
        p1 = (JEWEL_X + (JEWEL_BASE_R + 3) * math.cos(a), (JEWEL_BASE_R + 3) * math.sin(a), 6.0)
        body -= cyl_between(p0, p1, 1.1)
    # push-to-talk button hole (GPIO16) with an inside spot-face so a panel nut fits
    a = math.radians(BUTTON_ANGLE)
    ca, sa = math.cos(a), math.sin(a)
    p_in = (JEWEL_X + 15.0 * ca, 15.0 * sa, BUTTON_Z)
    p_out = (JEWEL_X + (JEWEL_BASE_R + 4.0) * ca, (JEWEL_BASE_R + 4.0) * sa, BUTTON_Z)
    body -= cyl_between(p_in, p_out, BUTTON_HOLE / 2)
    body -= cyl_between(p_in, (JEWEL_X + (_jewel_r_at(BUTTON_Z) - 2.8) * ca, (_jewel_r_at(BUTTON_Z) - 2.8) * sa, BUTTON_Z), 6.5)
    # GPIO expansion slot (Dupont lead from the 8-pin header)
    g = math.radians(GPIO_SLOT_ANGLE)
    body -= Pos(JEWEL_X + (JEWEL_BASE_R - 1.0) * math.cos(g), (JEWEL_BASE_R - 1.0) * math.sin(g), BUTTON_Z) * Rot(
        0, 0, GPIO_SLOT_ANGLE) * Box(14.0, GPIO_SLOT[0], GPIO_SLOT[1])
    return body


def make_pod_backplate():
    """Curved cover that closes the jewel setting from the hand side. Its fingers push the
    display board up against the bezel lip; a ring locates a 20 mm round speaker."""
    plate = _backplate_region(shrink=0.25)
    zt = JEWEL_TOP_Z - JEWEL_TOP_T
    board_back = zt - BOARD_DEPTH
    for k in range(4):
        a = math.radians(45 + 90 * k)
        r = BOARD_DIA / 2 - 2.5
        plate += Pos(JEWEL_X + r * math.cos(a), r * math.sin(a), 0.5) * Cylinder(
            1.6, board_back + RETAINER_FINGER_H - 0.5, align=(Align.CENTER, Align.CENTER, Align.MIN))
    ring = Pos(JEWEL_X, 0, 0.5) * (Cylinder(12.2, BACKPLATE_T + 1.5, align=(Align.CENTER, Align.CENTER, Align.MIN))
                                   - Cylinder(10.4, 10, align=(Align.CENTER, Align.CENTER, Align.MIN)))
    plate += ring
    plate -= _below_skin()
    for k in range(4):
        a = math.radians(45 + 90 * k)
        x, y = JEWEL_X + BACKPLATE_SCREW_R * math.cos(a), BACKPLATE_SCREW_R * math.sin(a)
        plate -= Pos(x, y, -10) * Cylinder(M2_CLEAR / 2, 20, align=(Align.CENTER, Align.CENTER, Align.MIN))
    return plate


# ---------------------------------------------------------------------------
# Digit armour, built in a DIGIT-LOCAL frame: origin = splay pivot on the knuckle line,
# +X along the digit, +Z dorsal, skin line at z = 0. Placed with digit_pose().
# ---------------------------------------------------------------------------
SEGMENT_NAMES = {"finger": ("link", "ring"), "thumb": ("prox", "tip")}


def _segments_of(name: str):
    return SEGMENT_NAMES["thumb" if name == "thumb" else "finger"]


def digit_joints(name: str):
    """Hinge x positions (digit-local): first flex hinge, then one per joint, then the tip end."""
    xs = [YOKE_REACH]
    for L in digit_joint_spacings(name):
        xs.append(xs[-1] + L)
    return xs


def _y_pin(x: float, z: float, length: float = 20.0):
    return Pos(x, 0, z) * Rot(90, 0, 0) * Cylinder(FINGER_PIN / 2, length)


def _knuckle_pair(x: float, web_x0: float, web_x1: float):
    out = None
    for s in (-1, 1):
        y0, y1 = sorted((s * 3.2, s * 7.6))
        k = Pos(x, (y0 + y1) / 2, FINGER_KN_R) * Rot(90, 0, 0) * Cylinder(FINGER_KN_R, y1 - y0)
        k += Pos((web_x0 + web_x1) / 2, (y0 + y1) / 2, 0.6 + FINGER_T / 2) * Box(abs(web_x1 - web_x0), y1 - y0, FINGER_T)
        out = k if out is None else out + k
    return out


def _centre_knuckle(x: float, web_x1: float):
    k = Pos(x, 0, FINGER_KN_R) * Rot(90, 0, 0) * Cylinder(FINGER_KN_R, 5.6)
    k += Pos((x + web_x1) / 2, 0, 0.6 + FINGER_T / 2) * Box(abs(web_x1 - x), 5.6, FINGER_T)
    return k


def _segment_shell(r: float, x0: float, x1: float, claw: bool, ring_front: bool):
    za = -r
    ri, ro = r + 0.6, r + 0.6 + FINGER_T
    L = x1 - x0
    axis = Pos(x0, 0, za) * Rot(0, 90, 0)
    band = axis * (Cylinder(ro, L, align=(Align.CENTER, Align.CENTER, Align.MIN))
                   - Pos(0, 0, -1) * Cylinder(ri, L + 2, align=(Align.CENTER, Align.CENTER, Align.MIN)))
    wedge = Plane.YZ.offset(x0 + L / 2) * Polygon((0, za), (40, za + 40), (-40, za + 40), align=None)
    plate = band & extrude(wedge, amount=L / 2 + 2, both=True)
    tip_len = min(7.0, L * 0.4)
    if claw:
        plate &= _planform_prism([(x0 - 1, -14), (x1 - tip_len, -14), (x1, 0), (x1 - tip_len, 14), (x0 - 1, 14)], 1.0)
    ridge_len = L - (tip_len + 3.0 if claw else 3.0)
    if ridge_len > 3.0:
        ridge_band = axis * (Cylinder(ro + 1.0, L, align=(Align.CENTER, Align.CENTER, Align.MIN))
                             - Pos(0, 0, -1) * Cylinder(ro - 0.4, L + 2, align=(Align.CENTER, Align.CENTER, Align.MIN)))
        plate += ridge_band & (Pos(x0 + 1.5 + ridge_len / 2, 0, za + ro) * Box(ridge_len, 3.0, 6.0))
    # open C-clip (240 deg wrap, opening toward the palm)
    w = min(FINGER_RING_W, L - 2.0)
    if L - w < 6.0:
        xr = x0 + (L - w) / 2
    else:
        xr = (x1 - w - (tip_len + 1.0 if claw else 2.0)) if ring_front else (x0 + 2.0)
    ring = Pos(xr, 0, za) * Rot(0, 90, 0) * (
        Cylinder(ri + FINGER_RING_T, w, align=(Align.CENTER, Align.CENTER, Align.MIN))
        - Pos(0, 0, -1) * Cylinder(ri, w + 2, align=(Align.CENTER, Align.CENTER, Align.MIN)))
    ring -= Pos(xr + w / 2, 0, za - 0.5 * ri - 25.0) * Box(w + 2, 60.0, 50.0)
    return plate + ring


def make_digit_yoke(name: str = ""):
    """Swivel between the hand-shell tab (vertical splay pin) and the first segment (flex hinge)."""
    z0, z1 = 3.2, 5.6
    x1 = YOKE_REACH
    plate = Cylinder(SPLAY_R, z1 - z0, align=(Align.CENTER, Align.CENTER, Align.MIN)).moved(Location((0, 0, z0)))
    plate += Pos(x1 / 2, 0, (z0 + z1) / 2) * Box(x1, 15.2, z1 - z0)
    for s in (-1, 1):
        y0, y1 = sorted((s * 3.2, s * 7.6))
        plate += Pos(x1, (y0 + y1) / 2, FINGER_KN_R) * Rot(90, 0, 0) * Cylinder(FINGER_KN_R, y1 - y0)
    plate -= Pos(x1, 0, FINGER_KN_R) * Rot(90, 0, 0) * Cylinder(FINGER_KN_R + 0.6, 6.0)
    plate -= _splay_pin_local() + _y_pin(x1, FINGER_KN_R)
    return plate


def ring_centre_x(name: str) -> float:
    """Digit-local X of the finger ring's centre (on the base phalanx, past the palm crease)."""
    tip, mid, bottom = DIGITS_IN[name]
    crease = YOKE_REACH + MCP_BACK + CREASE_OFFSET[name] - KNUCKLE_OFFSET[name]
    return crease + RING_PAST_CREASE * bottom * IN


def finger_hinges(name: str):
    """Digit-local (x, z) of the finger's two hinges: link <-> yoke, then link <-> ring."""
    x_ring = ring_centre_x(name) - RING_BAND_W / 2 - RING_HINGE_GAP - FINGER_KN_R
    return [(YOKE_REACH, FINGER_KN_R), (x_ring, RING_CLEAR + FINGER_KN_R)]


def make_finger_link(name: str):
    """Dorsal link: a bar with a centre hinge knuckle at each end (yoke end, ring end)."""
    (xa, za), (xb, zb) = finger_hinges(name)
    z_lo, z_hi = RING_CLEAR, RING_CLEAR + FINGER_T
    face = Plane.XZ * (Pos(xa, za) * Circle(FINGER_KN_R) + Pos(xb, zb) * Circle(FINGER_KN_R)
                       + Pos((xa + xb) / 2, (z_lo + z_hi) / 2) * Rectangle(xb - xa, z_hi - z_lo))
    link = extrude(face, amount=RING_STRAP_W / 2, both=True)
    sides = link.faces().filter_by(Axis.Y)
    link = chamfer(sides.edges(), LINK_EDGE)
    return link - _y_pin(xa, za) - _y_pin(xb, zb)


def make_finger_ring(name: str):
    """Slide-on finger ring: closed comfort-fit band round the base phalanx, with a pair of
    hinge ears on its crown (same spacing and pin as the yoke) that take the link's knuckle."""
    r = FINGER_R[name][0]
    ri = r + RING_CLEAR
    ro = ri + RING_BAND_T
    xc = ring_centre_x(name)
    x0 = xc - RING_BAND_W / 2
    # comfort-fit band: a fully rounded profile revolved about the finger axis (no sharp
    # edges inside or out)
    prof = Plane.XZ * Pos((ri + ro) / 2, RING_BAND_W / 2) * RectangleRounded(
        RING_BAND_T, RING_BAND_W, RING_EDGE_R)
    ring = Pos(x0, 0, -r) * Rot(0, 90, 0) * revolve(prof, Axis.Z, 360)
    # ears: round hinge eye blended down onto the band with a gentle ramp (prints without
    # supports standing on the ring's front face)
    hx, hz = finger_hinges(name)[1]
    t = math.radians(20.0)                       # ramp tangent point on the eye
    x_toe = xc + RING_BAND_W / 2 - 1.5
    z_base = -4.0                                # buried in the band / trimmed by the bore
    side = Polygon((hx - FINGER_KN_R, z_base), (hx - FINGER_KN_R, hz), (hx, hz),
                   (hx + FINGER_KN_R * math.sin(t), hz + FINGER_KN_R * math.cos(t)),
                   (x_toe, 0.0), (x_toe, z_base), align=None)
    ear_face = Plane.XZ * (side + Pos(hx, hz) * Circle(FINGER_KN_R))
    for s in (-1, 1):
        ear = Pos(0, s * 5.4, 0) * extrude(ear_face, amount=2.2, both=True)
        ring += ear
    # keep the finger's own space clear, then the hinge pin
    ring -= Pos(x0 - 30.0, 0, -r) * Rot(0, 90, 0) * Cylinder(ri, RING_BAND_W + 60.0,
                                                             align=(Align.CENTER, Align.CENTER, Align.MIN))
    ring -= _y_pin(hx, hz)
    return ring


def make_digit_segment(name: str, which: str):
    """Digit part in digit-local coordinates. which: 'yoke', 'link', 'ring', or (thumb) 'prox' / 'tip'."""
    if which == "yoke":
        return make_digit_yoke(name)
    if which == "link":
        return make_finger_link(name)
    if which == "ring":
        return make_finger_ring(name)
    segs = _segments_of(name)
    k = segs.index(which)
    xs = digit_joints(name)
    last = k == len(segs) - 1
    r = FINGER_R[name][k]
    order = (FINGER_NAMES + ("thumb",)).index(name)
    ring_front = (k + order) % 2 == 0
    x0 = xs[k] + FINGER_GAP
    x1 = xs[k + 1] if last else xs[k + 1] - FINGER_GAP
    seg = _segment_shell(r, x0, x1, claw=last, ring_front=ring_front)
    seg += _centre_knuckle(xs[k], x0 + 1.0)
    seg -= _y_pin(xs[k], FINGER_KN_R)
    if not last:
        seg += _knuckle_pair(xs[k + 1], x1 - 1.0, xs[k + 1])
        seg -= _y_pin(xs[k + 1], FINGER_KN_R)
    return seg


# ---------------------------------------------------------------------------
# Reference envelopes for purchased parts (assembly only, not printed)
# ---------------------------------------------------------------------------
def ref_display_board():
    zt = JEWEL_TOP_Z - JEWEL_TOP_T
    return Pos(JEWEL_X, 0, zt - BOARD_DEPTH) * Cylinder(BOARD_DIA / 2, BOARD_DEPTH, align=(Align.CENTER, Align.CENTER, Align.MIN))


def ref_power_bank():
    x0 = POD_REAR_X + CAP_T + 3.0
    return Pos(x0 + BANK_L / 2, 0, bank_floor_z() + BANK_H / 2 + 0.1) * Box(BANK_L, BANK_W, BANK_H)


def ref_hid_dongle():
    """ESP32-S3 USB-A PC dongle docked in the pod's nose (global frame)."""
    L, W, H = DONGLE
    return Pos(BAY_X[0] + BAY_LEDGE + 0.4 + L / 2, -BAY_HALF_W + 0.3 + W / 2, bay_floor_z() + H / 2 + 0.1) * Box(L, W, H)
