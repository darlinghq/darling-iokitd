#!/usr/bin/env python3
"""Host test for the shared memory of an IOHIDQueue (HostHIDQueueLayout.h).

IOKitUser's IODataQueueClient.c and tests/host-hid-queue-test.c are built
natively with clang and AddressSanitizer, against stand-ins for the few Mach
declarations they need. IOHIDQueueHeader is taken from IOKitUser's
IOHIDLibUserClient.h.

Usage: python3 tests/host-hid-queue.py [IOKitUser] [IOHIDLibUserClient.h]

IOKitUser defaults to ../IOKitUser next to iokitd, the header to the one of
that IOKitUser.
"""
import os, re, shutil, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
iokituser = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "..", "IOKitUser")
header = sys.argv[2] if len(sys.argv) > 2 else os.path.join(iokituser, "darling", "include", "IOKit", "hid", "IOHIDLibUserClient.h")
client = os.path.join(iokituser, "IODataQueueClient.c")
shared = os.path.join(iokituser, "darling", "include", "IOKit", "IODataQueueShared.h")
if shutil.which("clang") is None:
    print("SKIP: clang is not installed")
    sys.exit(0)

for path in (client, shared, header):
    if not os.path.isfile(path):
        sys.exit("FAIL missing " + path)
with open(header) as f:
    typedef = re.search(r"typedef struct _IOHIDQueueHeader\s*\{[^}]*\}\s*IOHIDQueueHeader;", f.read())
if not typedef:
    sys.exit("FAIL no IOHIDQueueHeader in " + header)

SHIMS = {
    "AvailabilityMacros.h": "#define AVAILABLE_MAC_OS_X_VERSION_10_5_AND_LATER\n",
    "libkern/OSAtomic.h": "",
    "IOKit/OSMessageNotification.h": "",
    "libkern/OSTypes.h": """#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint32_t UInt32;
typedef uint8_t UInt8;
typedef unsigned char Boolean;
""",
    "mach/port.h": "#pragma once\ntypedef unsigned int mach_port_t;\n#define MACH_PORT_NULL 0\n",
    "mach/message.h": """#pragma once
#include <mach/port.h>
typedef unsigned int mach_msg_size_t;
typedef struct {
    unsigned msgh_bits; mach_msg_size_t msgh_size;
    mach_port_t msgh_remote_port, msgh_local_port, msgh_voucher_port; int msgh_id;
} mach_msg_header_t;
typedef struct { unsigned msgh_trailer_type, msgh_trailer_size; } mach_msg_trailer_t;
""",
    "mach/mach.h": """#pragma once
#include <mach/message.h>
#include <string.h>
typedef int kern_return_t;
typedef unsigned int mach_msg_type_number_t;
typedef int* mach_port_info_t;
typedef struct { unsigned mpl_qlimit; } mach_port_limits_t;
enum { KERN_SUCCESS, KERN_FAILURE = 5, MACH_MSG_SUCCESS = 0 };
enum { MACH_SEND_MSG = 1, MACH_RCV_MSG = 2, MACH_SEND_TIMEOUT = 0x10, MACH_MSG_TIMEOUT_NONE = 0 };
enum { MACH_SEND_INVALID_DEST = 0x10000003, MACH_SEND_TIMED_OUT = 0x10000004 };
enum { MACH_MSG_TYPE_MOVE_SEND = 17, MACH_MSG_TYPE_MOVE_SEND_ONCE = 18, MACH_MSG_TYPE_COPY_SEND = 19 };
enum { MACH_PORT_RIGHT_RECEIVE = 1, MACH_PORT_LIMITS_INFO = 1, MACH_PORT_LIMITS_INFO_COUNT = 1 };
#define MACH_MSGH_BITS(remote, local) ((remote) | ((local) << 8))
#define MACH_MSGH_BITS_LOCAL(bits) (((bits) >> 8) & 0x1f)
#define MACH_PORT_VALID(port) ((port) != MACH_PORT_NULL)
kern_return_t mach_msg(mach_msg_header_t*, int, mach_msg_size_t, mach_msg_size_t, mach_port_t, unsigned, mach_port_t);
// only the notification port calls of the client, which the test does not make
static inline mach_port_t mach_task_self(void) { return 1; }
static inline kern_return_t mach_port_allocate(mach_port_t t, int r, mach_port_t* p) { return KERN_FAILURE; }
static inline kern_return_t mach_port_get_attributes(mach_port_t t, mach_port_t p, int f, mach_port_info_t i, mach_msg_type_number_t* c) { return KERN_FAILURE; }
static inline kern_return_t mach_port_set_attributes(mach_port_t t, mach_port_t p, int f, mach_port_info_t i, mach_msg_type_number_t c) { return KERN_FAILURE; }
static inline kern_return_t mach_port_mod_refs(mach_port_t t, mach_port_t p, int r, int d) { return KERN_FAILURE; }
static inline kern_return_t mach_port_deallocate(mach_port_t t, mach_port_t p) { return KERN_FAILURE; }
static inline void mach_msg_destroy(mach_msg_header_t* h) {}
""",
    "IOKit/IOReturn.h": """#pragma once
typedef int IOReturn;
enum { kIOReturnSuccess, kIOReturnError, kIOReturnBadArgument, kIOReturnUnderrun, kIOReturnOverrun, kIOReturnNoSpace };
""",
    "IOKit/hid/IOHIDLibUserClient.h": "#pragma once\n#include <stdint.h>\n" + typedef.group(0) + "\n",
}

with tempfile.TemporaryDirectory(prefix="hid-queue-test.") as work:
    for name, text in SHIMS.items():
        os.makedirs(os.path.dirname(os.path.join(work, name)), exist_ok=True)
        with open(os.path.join(work, name), "w") as f:
            f.write(text)
    shutil.copy(shared, os.path.join(work, "IOKit", "IODataQueueShared.h"))
    shutil.copy(os.path.join(iokituser, "IODataQueueClient.h"), os.path.join(work, "IOKit", "IODataQueueClient.h"))

    cc = ["clang", "-g", "-fsanitize=address", "-I", work, "-I", os.path.join(here, "..", "src"), "-I", iokituser]
    obj = os.path.join(work, "client.o")
    exe = os.path.join(work, "test")
    subprocess.check_call(cc + ["-w", "-c", "-o", obj, client])
    subprocess.check_call(cc + ["-Wall", "-o", exe, os.path.join(here, "host-hid-queue-test.c"), obj])
    status = subprocess.call([exe])

sys.exit(1 if status else 0)
