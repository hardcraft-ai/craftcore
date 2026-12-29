# SPDX-License-Identifier: Apache-2.0
"""The suites' library: craftcore's device library (testing/craftcore_device.py), found from here."""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "testing"))
from craftcore_device import Device  # noqa: E402,F401
