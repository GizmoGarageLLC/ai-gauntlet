"""AI Gauntlet part: middle_yoke (digit-local frame). Edit measurements in ../gauntlet_lib.py."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import gauntlet_lib as g  # noqa: E402
from cadpy.assembly import label_shape  # noqa: E402


def gen_step():
    return label_shape(g.make_digit_segment("middle", "yoke"), "middle_yoke")
