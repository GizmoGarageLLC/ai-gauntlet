"""AI Gauntlet part: pod_backplate_mosaico  (ESP-Mosaico variant of pod_backplate). Edit parameters in ../mosaico_lib.py."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import mosaico_lib as m  # noqa: E402
from cadpy.assembly import label_shape  # noqa: E402


def gen_step():
    return label_shape(m.make_pod_backplate_mosaico(), "pod_backplate_mosaico")
