"""AI Gauntlet part: bay_cap  (generator for bay_cap.step / STL). Edit parameters in ../gauntlet_lib.py."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import gauntlet_lib as g  # noqa: E402
from cadpy.assembly import label_shape  # noqa: E402


def gen_step():
    return label_shape(g.make_bay_cap(), "bay_cap")
