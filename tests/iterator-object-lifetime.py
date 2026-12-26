#!/usr/bin/env python3
# Copyright (C) 2026 Joshua C
"""Host test: an IOIterator keeps the objects it may still hand out alive.

An iterator (IOServiceGetMatchingServices, a registry iterator) or a service
notification holds registry objects that the client fetches later with
IOIteratorNext. Meanwhile the object can leave the registry: a monitor
unregisters a device that was unplugged and lets go of it. A termination
notification even holds nothing but such objects. If the iterator does not
hold a reference of its own, the object is deleted while the iterator still
points at it, and the next is_io_iterator_next() reads freed memory to reply
with its port.

The test builds the real src/IOIterator.cpp with AddressSanitizer against
stand-ins for Mach, dispatch and IOObject. The stand-in IOObject counts
references and deletes the object when the last one goes, the way iokitd
deletes an object on its no-senders notification; releaseLater() is queued
and run after the "reply", like the main queue does. It checks:
  - an object that loses its last outside reference while an iterator holds
    it can still be fetched (ASan reports a heap-use-after-free otherwise);
  - append() and remove() take and drop a reference;
  - a plain iterator keeps returned objects for reset(); one that hands
    objects out once (a notification) lets go of each after returning it;
  - once the iterators are gone, every object is gone too (no leak).

Usage: python3 tests/iterator-object-lifetime.py [source dir]
CXX may name the C++ compiler (default clang++).
"""
import os, shutil, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "src")
cxx = os.environ.get("CXX") or shutil.which("clang++")
if cxx is None:
    print("SKIP: clang++ not found")
    sys.exit(0)

HEADERS = {
    "mach/mach.h": """
#pragma once
#include <stdint.h>
typedef unsigned mach_port_t; typedef int kern_return_t; typedef int boolean_t;
typedef struct { int unused; } mach_msg_header_t;
#define MACH_PORT_NULL 0u
""",
    "dispatch/dispatch.h": "#pragma once\ntypedef void* dispatch_source_t;\n",
    "IOKit/IOReturn.h": """
#pragma once
typedef kern_return_t IOReturn;
#define kIOReturnSuccess 0
#define kIOReturnNoDevice ((IOReturn)0xe00002c0)
#define kIOReturnBadArgument ((IOReturn)0xe00002c2)
""",
    "iokitmigServer.h": """
#pragma once
kern_return_t is_io_iterator_next(mach_port_t iterator, mach_port_t *object);
kern_return_t is_io_iterator_reset(mach_port_t iterator);
kern_return_t is_io_iterator_is_valid(mach_port_t iterator, boolean_t *is_valid);
""",
}

HARNESS = r"""
#include "IOIterator.h"
#include <IOKit/IOReturn.h>
extern "C" {
#include "iokitmigServer.h"
}
#include <cstdio>
#include <functional>
#include <map>
#include <vector>

// Stand-in for iokitd's IOObject: one reference per send right, deleted when the last goes
std::unordered_map<mach_port_t, IOObject*> IOObject::m_objects;
static std::map<IOObject*, int> g_refs;
static std::vector<IOObject*> g_later;
static mach_port_t g_nextPort = 100;
static int g_live;

IOObject::IOObject() : m_port(g_nextPort++) { m_objects[m_port] = this; g_refs[this] = 1; g_live++; }
IOObject::~IOObject() { m_objects.erase(m_port); g_refs.erase(this); g_live--; }
bool IOObject::conformsTo(const char*) { return false; }
void IOObject::retain() { g_refs[this]++; }
void IOObject::release() { if (--g_refs[this] == 0) delete this; }
void IOObject::releaseLater() { g_later.push_back(this); }
IOObject* IOObject::lookup(mach_port_t p) { auto it = m_objects.find(p); return it == m_objects.end() ? nullptr : it->second; }
boolean_t IOObject::deathNotify(mach_msg_header_t*, mach_msg_header_t*) { return 0; }

// What the main queue does after the reply went out
static void drainLater() { std::vector<IOObject*> later; later.swap(g_later); for (IOObject* o : later) o->release(); }

struct Device : IOObject
{
	const char* className() const override { return "Device"; }
};

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// IOIteratorNext as the client sees it: the port in the reply, or 0
static mach_port_t clientNext(IOIterator* it)
{
	mach_port_t port = 0;
	kern_return_t kr = is_io_iterator_next(it->port(), &port);
	return kr == kIOReturnSuccess ? port : 0;
}

int main()
{
	// The registry's references
	Device* a = new Device; Device* b = new Device;
	mach_port_t aPort = a->port(), bPort = b->port();

	// IOServiceGetMatchingServices: an iterator over both, not yet walked
	IOIterator* it = new IOIterator({a, b});
	CHECK(g_refs[a] == 2 && g_refs[b] == 2, "the iterator holds no reference: a=%d b=%d", g_refs[a], g_refs[b]);

	// The device behind a is unplugged: the monitor unregisters it and lets go of it
	a->release();
	CHECK(clientNext(it) == aPort, "the unplugged device was not handed out");
	CHECK(clientNext(it) == bPort, "the second device was not handed out");
	CHECK(clientNext(it) == 0, "the iterator did not end");

	// A plain iterator keeps what it returned, for IOIteratorReset
	CHECK(is_io_iterator_reset(it->port()) == kIOReturnSuccess, "reset failed");
	CHECK(clientNext(it) == aPort, "after a reset the unplugged device is gone");

	// append() and remove() take and drop a reference
	Device* c = new Device;
	it->append(c);
	CHECK(g_refs[c] == 2, "append() took no reference: %d", g_refs.count(c) ? g_refs[c] : 0);
	it->remove(c);
	CHECK(g_refs.count(c) && g_refs[c] == 1, "remove() did not drop its reference");
	c->release();

	// The client lets go of the iterator: it lets go of what it held, and a is deleted now
	it->release();
	drainLater();
	CHECK(IOObject::lookup(aPort) == nullptr, "the unplugged device outlived the iterator");
	CHECK(g_refs.count(b) && g_refs[b] == 1, "the iterator kept a reference to b: %d", g_refs.count(b) ? g_refs[b] : 0);

	// A termination notification: it only ever holds services that were just removed
#ifndef HAVE_HAND_OUT_ONCE
	CHECK(false, "IOIterator cannot hand objects out once, as a notification does");
	it = nullptr;
	b->release();
#else
	IOIterator* terminated = new IOIterator({}, true);
	Device* d = new Device;
	mach_port_t dPort = d->port();
	terminated->append(d);   // the registry announces that d is terminated ...
	d->release();            // ... and the monitor lets go of it
	CHECK(clientNext(terminated) == dPort, "the terminated device was not handed out");
	CHECK(IOObject::lookup(dPort) != nullptr, "the terminated device was deleted before the reply went out");
	drainLater();            // the reply went out
	CHECK(IOObject::lookup(dPort) == nullptr, "a notification kept the device it handed out");
	CHECK(clientNext(terminated) == 0, "the notification did not end");

	// A notification holding devices nobody asked for yet lets go of them when it goes
	Device* e = new Device;
	terminated->append(e);
	e->release();
	terminated->release();
	drainLater();

	b->release();
#endif
	CHECK(g_live == 0, "%d objects are left over", g_live);

	if (!failures)
		printf("PASS: IOIterator keeps the objects it may hand out alive, and lets go of them afterwards\n");
	return failures ? 1 : 0;
}
"""

tmp = tempfile.mkdtemp(prefix="iterator-lifetime.")
try:
    for name, text in HEADERS.items():
        p = os.path.join(tmp, name)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        open(p, "w").write(text)
    harness = os.path.join(tmp, "harness.cpp")
    open(harness, "w").write(HARNESS)
    exe = os.path.join(tmp, "t")
    header = open(os.path.join(src, "IOIterator.h")).read()
    defines = ["-DHAVE_HAND_OUT_ONCE"] if "handOutOnce" in header else []
    r = subprocess.run([cxx] + defines + [ "-std=c++17", "-g", "-fsanitize=address", "-fno-omit-frame-pointer",
        "-I" + src, "-I" + tmp, os.path.join(src, "IOIterator.cpp"), harness, "-o", exe],
        capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stderr)
        print("FAIL: does not build")
        sys.exit(1)
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
    r = subprocess.run([exe], capture_output=True, text=True, env=env)
    sys.stdout.write(r.stdout)
    if r.returncode != 0:
        err = r.stderr.splitlines()
        summary = [l for l in err if "ERROR: AddressSanitizer" in l or "SUMMARY" in l]
        print("\n".join(summary or err[-20:]))
        if "PASS" not in r.stdout:
            print("FAIL: IOIterator does not keep its objects alive")
        sys.exit(1)
    sys.exit(0)
finally:
    shutil.rmtree(tmp)
