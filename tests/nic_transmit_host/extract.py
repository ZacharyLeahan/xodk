# SPDX-License-Identifier: MIT
"""Exercise the production ring producer and completion DPC with a simulated interrupt."""
from pathlib import Path
import sys

source = (Path(__file__).resolve().parents[2] / "src/network/nic/nic.cpp").read_text(encoding="utf-8")


def method(name):
    start = source.index("void " + name + "(")
    return source[start:source.index("\n}", start) + 2]


Path(sys.argv[1]).write_text(method("HandleTransmitted") + "\n" + method("SubmitTransmitBuffers") + "\n", encoding="utf-8")
