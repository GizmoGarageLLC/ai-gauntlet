"""
Hand-top variant for the Espressif ESP-Mosaico (cased, 2.16" square touch AMOLED).

Replaces hand_shell + pod_backplate only; every other gauntlet part is shared and unchanged.
Same hand-local frame as gauntlet_lib.py: +X to the fingers, +Y pinky side, +Z up.

As worn (fingers pointing away from you):
  * USB-C, POWER and BOOT face right (the thumb side, -Y)
  * the AI button and the speaker face left (+Y)
  * the two 2x10 GPIO headers face the fingers (H1) and the wrist (H2). Both sides are fully
    open, because plug-on modules are as wide as the device and butt against its side.
The frame is symmetric, so the device can also be fitted turned 180 deg: USB-C left, H2 to the
fingers. The camera module only works in H2, and only the finger side has room for it.

The device rests on a solid square on the backplate (no pegs).
"""

from __future__ import annotations

import math

from build123d import (Align, Axis, Box, Cylinder, Plane, Pos, RectangleRounded, Rot, chamfer,
                       extrude, loft)

import gauntlet_lib as g

# --- ESP-Mosaico, measured on Espressif's enclosure STL (44.9 x 44.9 x 11.1 mm). Retail listings
# say 45.19 x 11.48, so the envelope uses the larger numbers. "Depth" = back from the front face.
MOS_W = 45.2                # width and height
MOS_DEPTH = 11.5
MOS_CORNER_R = 1.5
MOS_USB = (0.0, 7.2, 9.2, 3.4)          # centre along the edge, depth, length, height
MOS_SIDE_BTN = (10.23, 7.2, 8.6, 2.6)   # POWER / BOOT, either side of the USB-C
MOS_AI_BTN = (12.9, 5.55, 6.0, 6.0)     # on the opposite edge, with the speaker slots
MOS_SPEAKER = (2.54, 5.55, 16.3, 2.5)
MOS_HEADER = (0.0, 7.6, 23.9, 3.6)      # 2x10 pin field on each GPIO side
MOS_SCREW_XY = 18.7                     # four case screws on the back, +/- from the centre

# --- fit
CLEAR_X = 0.4               # toward the corner stops, per side
CLEAR_Y = 0.4               # toward the side rails, per side
SCREEN_WINDOW = 40.0        # square opening (lit area 38.4, visible glass 43.5)
SCREEN_WINDOW_R = 3.0

# --- frame
TOP_Z = g.JEWEL_TOP_Z       # same height as the round version
LIP_T = g.JEWEL_TOP_T
FRONT_Z = TOP_Z - LIP_T     # device front face
BACK_Z = FRONT_Z - MOS_DEPTH
BASE_HALF = 29.5            # square frame, half width at the plate
TOP_HALF = 26.4             # ... and at the top
FRAME_R = 4.0
STOP_T = 1.2                # corner stops that keep the device from sliding out of the open sides
STOP_W = 2.4                # how far each stop reaches in front of the device's edge
SILL_DROP = 0.9             # open GPIO sides are cut to this far below the device's back
WINDOW_HALF = 17.0          # USB / AI-button side openings: half length
WINDOW_TOP_DEPTH = 2.4      # top edge of those openings, back from the front face

# --- backplate
PLATE_HALF = 28.0
PLATE_R = 3.0
PLATE_SCREW = 24.9          # M2 screws at (+/-, +/-)
SQUARE_CLEAR = 0.6          # solid square <-> frame, per side
SQUARE_EXTRA_H = 0.0        # + = more pressure on the device, - = less
SCREW_HEAD_POCKET = (6.0, 1.6)   # dia x depth: relief for the device's own screw heads

SEAT_X = MOS_W / 2 + CLEAR_X
SEAT_Y = MOS_W / 2 + CLEAR_Y
_BOTTOM = (Align.CENTER, Align.CENTER, Align.MIN)


def _prism(hx: float, hy: float, r: float, z0: float, z1: float):
    return Pos(0, 0, z0) * extrude(RectangleRounded(2 * hx, 2 * hy, r), amount=z1 - z0)


def _taper(h0: float, h1: float, r: float, z0: float, z1: float):
    return loft([Plane.XY.offset(z0) * RectangleRounded(2 * h0, 2 * h0, r),
                 Plane.XY.offset(z1) * RectangleRounded(2 * h1, 2 * h1, r)])


def _backplate_region(shrink: float = 0.0):
    h = PLATE_HALF - shrink
    return _prism(h, h, PLATE_R, -20, 20) & g._hand_band(g.HAND_R, g.HAND_R + g.BACKPLATE_T)


def _corners(d: float):
    return [(sx * d, sy * d) for sx in (-1, 1) for sy in (-1, 1)]


def make_hand_shell_mosaico():
    plate = g._hand_band(g.HAND_R, g.HAND_R + g.HAND_T) & g._planform_prism(g.hand_outline(), 1.0)
    frame = _taper(BASE_HALF, TOP_HALF, FRAME_R, -3.0, TOP_Z)
    frame = chamfer(frame.edges().group_by(Axis.Z)[-1], g.JEWEL_CHAMFER)

    # GPIO sides: nothing above the sill beyond the corner stops
    x_end = SEAT_X + STOP_T
    sill_z = BACK_Z - SILL_DROP
    for s in (-1, 1):
        frame -= Pos(s * (x_end + 10), 0, sill_z + 15) * Box(20, 80, 30)
    body = plate + frame

    # wrist pivot lugs and finger splay tabs: identical to the round version
    ax, az = g.HAND_LUG_AXIS
    for s in (-1, 1):
        yr = tuple(sorted((s * g.FIXED_LUG_Y[0], s * g.FIXED_LUG_Y[1])))
        body += g.lug(ax, az, yr, base_dx=+6.0, base_z0=-1.0)
    for name in g.FINGER_NAMES:
        body += g.digit_mount_location(name) * g._digit_tab_local()

    # ================= cuts =================
    body -= g._below_skin()
    for name in g.FINGER_NAMES:
        body -= g.digit_mount_location(name) * g._splay_pin_local()
    for s in (-1, 1):       # swing clearance for the wrist link's hand-end lugs
        y0, y1 = sorted((s * (g.LINK_LUG_Y[0] - g.LUG_GAP), s * (g.LINK_LUG_Y[1] + g.LUG_GAP / 2)))
        body -= g.cyl_between((ax, y0, az), (ax, y1, az), g.LUG_R + 1.0)

    # seat, open from below; screen window with a bevelled edge
    body -= _prism(SEAT_X, SEAT_Y, MOS_CORNER_R, -10, FRONT_Z)
    w = SCREEN_WINDOW / 2
    body -= _prism(w, w, SCREEN_WINDOW_R, FRONT_Z - 1, TOP_Z + 2)
    body -= _taper(w, w + 1.5, SCREEN_WINDOW_R, TOP_Z - 1.0, TOP_Z + 0.01)

    # GPIO sides: open between the corner stops, from the sill to the lip
    for s in (-1, 1):
        body -= Pos(s * SEAT_X, 0, (sill_z + FRONT_Z) / 2) * Box(
            2 * STOP_T + 2, 2 * (MOS_W / 2 - STOP_W), FRONT_Z - sill_z)

    # USB-C / POWER / BOOT side and AI button / speaker side: same opening, flared outward
    z0, z1 = BACK_Z, FRONT_Z - WINDOW_TOP_DEPTH
    zc, h = (z0 + z1) / 2, z1 - z0
    for s in (-1, 1):
        face = Pos(0, 0, zc) * Rot(-90 * s, 0, 0)      # local +Z points out of the side
        inner, outer = SEAT_Y - 1.0, BASE_HALF + 0.5
        body -= loft([face * Pos(0, 0, inner) * RectangleRounded(2 * WINDOW_HALF, h, 2.0),
                      face * Pos(0, 0, outer) * RectangleRounded(2 * WINDOW_HALF + 4, h + 2.4, 3.0)])

    body -= _backplate_region()
    for x, y in _corners(PLATE_SCREW):
        body -= Pos(x, y, -5) * Cylinder(g.M2_PILOT / 2, 11.5, align=_BOTTOM)
    return body


def make_pod_backplate_mosaico():
    """Curved cover with one solid square that carries the whole back of the device."""
    hx, hy = SEAT_X - SQUARE_CLEAR, SEAT_Y - SQUARE_CLEAR
    top = BACK_Z + SQUARE_EXTRA_H
    plate = _backplate_region(shrink=0.25) + _prism(hx, hy, MOS_CORNER_R, -10, top)
    plate -= g._below_skin()
    d, depth = SCREW_HEAD_POCKET
    for x, y in _corners(MOS_SCREW_XY):
        plate -= Pos(x, y, top - depth) * Cylinder(d / 2, depth + 1, align=_BOTTOM)
    for x, y in _corners(PLATE_SCREW):
        plate -= Pos(x, y, -10) * Cylinder(g.M2_CLEAR / 2, 30, align=_BOTTOM)
    return plate


def ref_mosaico():
    """Device envelope with its ports sunk in, USB-C to the right as worn (not printed)."""
    h = MOS_W / 2
    dev = _prism(h, h, MOS_CORNER_R, BACK_Z, FRONT_Z)

    def port(side, spec, sign=1):
        c, depth, length, height = spec
        return Pos(sign * c, side * h, FRONT_Z - depth) * Box(length, 1.0, height)

    dev -= port(-1, MOS_USB)
    for s in (-1, 1):
        dev -= port(-1, MOS_SIDE_BTN, s)
        c, depth, length, height = MOS_HEADER
        dev -= Pos(s * h, c, FRONT_Z - depth) * Box(1.0, length, height)
    dev -= port(1, MOS_AI_BTN)
    return dev
