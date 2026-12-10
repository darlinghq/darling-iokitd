// Copyright (C) 2026 Lubos Dolezel
//
// Guest test (Darling, iokitd running; also runs on macOS): the platform expert device is the one child of the
// registry root in the IODeviceTree plane, under the name it has in the IOService plane (the model), as on
// macOS 10.14.4 and 26.7.3 (observed with ioreg -p IODeviceTree and IORegistryEntryGetChildIterator).
// Prints PASS or FAIL.
#include <IOKit/IOKitLib.h>
#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL %s\n", m); failures++; } } while (0)

// The name and class of the children of the root in a plane; returns how many are IOPlatformExpertDevice.
static int platformChildren(const io_name_t plane, io_name_t nameOut)
{
	io_registry_entry_t root = IORegistryGetRootEntry(kIOMasterPortDefault);
	io_iterator_t it = 0;
	int count = 0;
	nameOut[0] = 0;
	if (IORegistryEntryGetChildIterator(root, plane, &it) != KERN_SUCCESS)
		return -1;
	for (io_object_t c; (c = IOIteratorNext(it)); IOObjectRelease(c)) {
		io_name_t cls, name;
		IOObjectGetClass(c, cls);
		IORegistryEntryGetName(c, name);
		if (strcmp(cls, "IOPlatformExpertDevice") == 0) {
			strcpy(nameOut, name);
			count++;
		}
	}
	IOObjectRelease(it);
	return count;
}

int main(void)
{
	io_name_t serviceName, treeName;
	int inService = platformChildren(kIOServicePlane, serviceName);
	int inTree = platformChildren(kIODeviceTreePlane, treeName);

	CHECK(inService == 1, "one platform expert device under the root in the IOService plane");
	CHECK(inTree == 1, "one platform expert device under the root in the IODeviceTree plane");
	CHECK(strcmp(serviceName, treeName) == 0, "the IODeviceTree entry has the name of the IOService entry");
	printf("%s\n", failures ? "FAIL" : "PASS");
	return failures != 0;
}
