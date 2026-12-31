"""Thread defaults for standalone inference processes."""

import os
from pathlib import Path


def inference_threads(device, precision="fp32"):
    if str(device) != "cpu" or precision != "fp32":
        return 1
    try:
        limit = len(os.sched_getaffinity(0))
    except (AttributeError, OSError):
        limit = os.cpu_count() or 1
    try:
        quota, period = Path("/sys/fs/cgroup/cpu.max").read_text().split()
        if quota != "max":
            limit = min(limit, int(quota) // int(period))
    except (OSError, ValueError, ZeroDivisionError):
        pass
    return max(1, min(limit, 8))
