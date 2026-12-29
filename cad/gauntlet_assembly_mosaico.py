"""AI Gauntlet, ESP-Mosaico hand top - full assembly (printed parts + purchased-part envelopes).

Global frame: +X toward the fingers, +Y pinky side, +Z dorsal (see gauntlet_lib.py).
Purchased parts (display board, power bank, USB receiver) are simplified envelopes
for fit review only - they are not printed. Digits are shown splayed per
FINGER_SPLAY_DEG and straight (uncurled).
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from build123d import Color, Location, Pos  # noqa: E402

import gauntlet_lib as g  # noqa: E402
import mosaico_lib as m  # noqa: E402
from cadpy.assembly import AssemblyHelper  # noqa: E402

ARMOUR = Color(0.38, 0.40, 0.44)      # gunmetal
ACCENT = Color(0.78, 0.58, 0.20)      # brass
SCREEN = Color(0.05, 0.35, 0.75)      # the "jewel"
REF = Color(0.85, 0.85, 0.82)


def gen_step():
    asm = AssemblyHelper("ai_gauntlet_mosaico")
    asm.add(g.make_bracer_top(), "bracer_top", color=ARMOUR)
    asm.add(g.make_pod_tail_cap(), "pod_tail_cap", color=ACCENT)
    asm.add(g.make_bay_cap(), "bay_cap", color=ACCENT)
    asm.add(g.make_bracer_bottom(), "bracer_bottom", color=ARMOUR)

    ax, az = g.PIVOT_A
    link = Location((ax, 0, az), (0, g.LINK_PITCH_DEG, 0)) * g.make_wrist_link()
    asm.add(link, "wrist_link", color=ACCENT)

    hand = Pos(*g.HAND_ORIGIN)
    asm.add(hand * m.make_hand_shell_mosaico(), "hand_shell_mosaico", color=ARMOUR)
    asm.add(hand * m.make_pod_backplate_mosaico(), "pod_backplate_mosaico", color=ACCENT)

    for name in g.FINGER_NAMES:
        pose = hand * g.digit_pose(name)
        asm.add(pose * g.make_digit_segment(name, "yoke"), name, "yoke", color=ACCENT)
        for seg in g._segments_of(name):
            asm.add(pose * g.make_digit_segment(name, seg), name, seg, color=ARMOUR)

    asm.add(hand * m.ref_mosaico(), "ref_esp_mosaico", color=SCREEN)
    asm.add(g.ref_hid_dongle(), "ref_esp32s3_pc_dongle", color=SCREEN)
    asm.add(g.ref_power_bank(), "ref_iniu_p50_power_bank", color=REF)
    return asm.build()
