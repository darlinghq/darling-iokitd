#!/usr/bin/env python3
"""Host test for iokitd's USB device support (HostUSB.c).

tests/host-usb-test.c (which includes HostUSB.c) is built natively.

Always checked:
  "abi"  - the usbfs ioctl numbers and structure layouts that HostUSB.c spells
           out match linux/usbdevice_fs.h;
  "tree" - a made-up sysfs and usbfs tree is listed and parsed: root hubs and
           interfaces left out, device and configuration descriptors,
           interfaces with their alternate settings and endpoints, location
           IDs, speeds, the descriptors read from a usbfs node, error paths of the
           requests.

Checked when the host has USB devices: every device is listed without error
(no device is opened).

Usage: python3 tests/host-usb.py
"""
import os, shutil, struct, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
if shutil.which("cc") is None:
    print("SKIP: cc is not installed")
    sys.exit(0)

work = tempfile.mkdtemp(prefix="usb-test.")
exe = os.path.join(work, "test")
subprocess.check_call(["cc", "-Wall", "-Wextra", "-o", exe, os.path.join(here, "host-usb-test.c")])

failed = False

def check(ok, what, output=""):
    global failed
    print(("ok   " if ok else "FAIL ") + what)
    if output and not ok:
        print(output)
    failed = failed or not ok

out = subprocess.run([exe, "abi"], capture_output=True, text=True)
check(out.returncode == 0 and "abi: ok" in out.stdout, "usbfs ABI", out.stdout + out.stderr)

# --- made-up tree ----------------------------------------------------------
sysfs = os.path.join(work, "sys")
usbfs = os.path.join(work, "dev")
os.makedirs(sysfs)

def device_descriptor(vid, pid, bcd_device, configs, cls=0, mps=64, strings=(1, 2, 3)):
    return struct.pack("<BBHBBBBHHHBBBB", 18, 1, 0x0200, cls, 0, 0, mps, vid, pid, bcd_device,
                       strings[0], strings[1], strings[2], configs)

def config(value, body, interfaces=1, total=None):
    length = 9 + len(body)
    return struct.pack("<BBHBBBBB", 9, 2, total if total else length, interfaces, value, 0, 0x80, 50) + body

def interface(number, alt, endpoints, cls=0xff):
    return struct.pack("<BBBBBBBBB", 9, 4, number, alt, endpoints, cls, 0, 0, 0)

def endpoint(address, attributes, size, interval=0):
    return struct.pack("<BBBBHB", 7, 5, address, attributes, size, interval)

def write_device(name, attrs, descriptors=None):
    path = os.path.join(sysfs, name)
    os.makedirs(path)
    for key, value in attrs.items():
        with open(os.path.join(path, key), "w", encoding="utf-8") as f:
            f.write(value + "\n")
    if descriptors is not None:
        with open(os.path.join(path, "descriptors"), "wb") as f:
            f.write(descriptors)

# Root hub (left out)
write_device("usb1", {"busnum": "1", "devnum": "1", "speed": "480"},
             device_descriptor(0x1d6b, 0x0002, 0x0601, 1, cls=9) + config(1, interface(0, 0, 1, 9) + endpoint(0x81, 3, 4, 12)))

# A vendor-specific audio-like device on 1-2, with a HID interface bound to usbhid
body = (interface(0, 0, 0)
        + interface(0, 1, 2) + endpoint(0x81, 2, 512) + endpoint(0x02, 2, 512)
        + interface(1, 0, 0, cls=3) + struct.pack("<BBHBBBH", 9, 0x21, 0x0111, 0, 1, 0x22, 40)
        + interface(2, 0, 1) + endpoint(0x83, 3, 64, 4))
example = device_descriptor(0x1209, 0x0001, 0x0123, 1) + config(1, body, interfaces=3)
write_device("1-2", {"busnum": "1", "devnum": "5", "speed": "480", "bConfigurationValue": "1",
                     "manufacturer": "Example Maker", "product": "Example Audio", "serial": ""}, example)
os.makedirs(os.path.join(sysfs, "1-2:1.1"))
os.makedirs(os.path.join(sysfs, "1-2:1.0"))

# A full-speed device behind a hub, unconfigured, with no usbfs node
write_device("2-1.4", {"busnum": "2", "devnum": "7", "speed": "12", "bConfigurationValue": ""},
             device_descriptor(0x1209, 0x0002, 0x0100, 1, mps=8) + config(1, interface(0, 0, 0)))

# A configuration whose wTotalLength is larger than what the file holds
write_device("3-1", {"busnum": "3", "devnum": "2", "speed": "5000", "bConfigurationValue": "1"},
             device_descriptor(0x1209, 0x0003, 0x0100, 1, cls=9) + config(1, interface(0, 0, 0), total=400))

# A SuperSpeed device whose first configuration claims to be longer than it is, with
# endpoint companion descriptors in the second and the longest string there can be
def companion(burst, attributes, per_interval):
    return struct.pack("<BBBBH", 6, 0x30, burst, attributes, per_interval)
write_device("3-2", {"busnum": "3", "devnum": "3", "speed": "5000", "bConfigurationValue": "2",
                     "product": "\u4e00" * 126},
             device_descriptor(0x1209, 0x0004, 0x0100, 2, cls=9)
             + config(1, interface(0, 0, 0), total=40)
             + config(2, interface(0, 0, 3) + endpoint(0x81, 2, 1024) + companion(15, 4, 0)
                      + endpoint(0x82, 1, 1024, 1) + companion(1, 2, 6144) + endpoint(0x03, 3, 64, 4)))

# A device that went away while being listed (no descriptors)
write_device("4-1", {"busnum": "4", "devnum": "3"})

os.makedirs(os.path.join(usbfs, "001"))
# The usbfs node of 1-2 (a plain file here) reads as its descriptors, as usbfs does
with open(os.path.join(usbfs, "001", "005"), "wb") as f:
    f.write(example)
# A configuration that claims 60 bytes and has 18
with open(os.path.join(usbfs, "001", "007"), "wb") as f:
    f.write(device_descriptor(0x1209, 0x0005, 0x0100, 2) + config(1, interface(0, 0, 0), total=60) + bytes(42)
            + config(2, interface(0, 0, 1) + endpoint(0x81, 2, 512)))

out = subprocess.run([exe, "tree", sysfs, usbfs], capture_output=True, text=True)
check(out.returncode == 0 and "tree: ok" in out.stdout, "made-up device tree", out.stdout + out.stderr)

out = subprocess.run([exe, "list", sysfs], capture_output=True, text=True)
check(out.returncode == 0 and "dev 1-2 1209:0001 loc 01200000 speed 2 cfg 1 settings 4" in out.stdout,
      "list output", out.stdout + out.stderr)

# --- the host's own devices ---------------------------------------------------
if os.path.isdir("/sys/bus/usb/devices"):
    out = subprocess.run([exe, "list"], capture_output=True, text=True)
    print(out.stdout, end="")
    check(out.returncode == 0, "host devices listed")
else:
    print("skip host devices: /sys/bus/usb/devices does not exist")

shutil.rmtree(work)
sys.exit(1 if failed else 0)
