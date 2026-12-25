#!/usr/bin/env python3
"""Host test for iokitd's GPU discovery (HostGPU.c, HostNVML.c).

HostGPU.c and HostNVML.c are built natively together with tests/host-gpu-test.c,
which checks
the reading of a fake sysfs DRM class directory (PCI, paravirtual and platform
GPUs, ordering), the names taken from a pci.ids file and the video memory read
through a fake NVML.

Usage: python3 tests/host-gpu.py
"""
import os, shutil, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
if shutil.which("cc") is None:
    print("SKIP: cc is not installed")
    sys.exit(0)

work = tempfile.mkdtemp(prefix="gpu-test.")
try:
    exe = os.path.join(work, "test")
    subprocess.check_call(["cc", "-Wall", "-Wextra", "-D_DEFAULT_SOURCE", "-o", exe,
                           os.path.join(here, "host-gpu-test.c"),
                           os.path.join(here, "..", "src", "HostGPU.c"),
                           os.path.join(here, "..", "src", "HostNVML.c")])
    sysfs = os.path.join(work, "drm")
    os.mkdir(sysfs)
    sys.exit(subprocess.call([exe, sysfs]))
finally:
    shutil.rmtree(work, ignore_errors=True)
