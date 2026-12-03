// Copyright (C) 2026 Lubos Dolezel
//
// Guest test (Darling, iokitd running; also runs on macOS): matching a service by its registry ID.
//
// IORegistryEntryIDMatching(id) is the matching dictionary {IORegistryEntryID: id}, which
// IOServiceGetMatchingService() resolves to the one service whose registry ID is 'id'. For every service
// IOServiceMatching("IOService") finds it checks that
//   - looking a service up by the ID IORegistryEntryGetRegistryEntryID() gave finds the same service;
//   - an ID that no service has finds nothing, including the ID with only the top bit flipped (the ID is a
//     64-bit number, so the comparison must not go through a signed or narrower type).
// Installed baseline: every lookup by ID fails. Candidate: PASS.
// Prints PASS or the first FAIL; exit status 0 on PASS.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <stdio.h>

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

static io_service_t lookUpByID(uint64_t id)
{
	return IOServiceGetMatchingService(kIOMasterPortDefault, IORegistryEntryIDMatching(id));
}

int main(void)
{
	io_iterator_t it;
	CHECK(IOServiceGetMatchingServices(kIOMasterPortDefault, IOServiceMatching("IOService"), &it) == KERN_SUCCESS, "no services");

	unsigned tried = 0;
	io_service_t service;
	while ((service = IOIteratorNext(it)) != IO_OBJECT_NULL)
	{
		uint64_t id = 0;
		CHECK(IORegistryEntryGetRegistryEntryID(service, &id) == KERN_SUCCESS, "no registry ID");

		io_service_t found = lookUpByID(id);
		CHECK(found != IO_OBJECT_NULL, "registry ID %llu: service not found", id);
		if (found != IO_OBJECT_NULL)
		{
			uint64_t foundID = 0;
			IORegistryEntryGetRegistryEntryID(found, &foundID);
			CHECK(foundID == id, "registry ID %llu found service %llu", id, foundID);
			IOObjectRelease(found);
		}

		// no service has a registry ID with the top bit set, as services get small sequential IDs
		io_service_t none = lookUpByID(id ^ (1ull << 63));
		CHECK(none == IO_OBJECT_NULL, "registry ID %llu with the top bit flipped found a service", id);
		if (none != IO_OBJECT_NULL)
			IOObjectRelease(none);

		tried++;
		IOObjectRelease(service);
	}
	IOObjectRelease(it);
	CHECK(tried > 0, "no service to try");

	if (failures)
	{
		printf("FAILED (%d)\n", failures);
		return 1;
	}
	printf("PASS (%u services)\n", tried);
	return 0;
}
