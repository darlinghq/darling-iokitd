// Copyright (C) 2026 Joshua C
//
// Guest test (Darling, iokitd running; also runs on macOS): the IOParentMatch key of a matching dictionary.
//
// IOParentMatch holds a second matching dictionary. A service matches only if one of its providers matches that
// dictionary: its direct provider or any provider above it in the IOService plane. The test checks, against the
// registry as IOKit's public calls show it:
//   - a value that is not a dictionary is ignored: IOPMrootDomain is found as without the key;
//   - a parent dictionary that no service matches finds nothing;
//   - a service is not its own parent;
//   - for every service and every service above it (found with IORegistryEntryGetParentIterator), matching by
//     the upper service's registry ID finds the lower one;
//   - a parent dictionary that has an IOParentMatch of its own walks on from that parent.
// On macOS some families' own matching (USB's, for one) refuses a dictionary with IOParentMatch, whatever its
// value. Such services are left out of the last two checks, and so is what lies above an entry with more than one
// parent. An entry above a service can also be one that matching never finds, because it is not a registered service
// (iokitd's entries above a HID device are such): it can't match a parent dictionary either, so it is passed over, but
// not what lies above it. Those checks also need a service that has another service above it; a registry without one
// prints a NOTE and checks only the first three.
// Without support for the key the first check fails: any dictionary with IOParentMatch finds nothing.
// Prints PASS or the FAIL lines; exit status 0 on PASS.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <stdio.h>

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

#define kMaxServices 512
#define kMaxAncestors 32

static uint64_t entryID(io_registry_entry_t entry)
{
	uint64_t id = 0;
	IORegistryEntryGetRegistryEntryID(entry, &id);
	return id;
}

// The registry IDs of the services a matching dictionary finds. Consumes the dictionary.
static int matchingIDs(CFMutableDictionaryRef matching, uint64_t* ids, int max)
{
	io_iterator_t it;
	if (IOServiceGetMatchingServices(kIOMasterPortDefault, matching, &it) != KERN_SUCCESS)
		return -1;
	int count = 0;
	io_service_t service;
	while ((service = IOIteratorNext(it)) != IO_OBJECT_NULL)
	{
		if (count < max)
			ids[count++] = entryID(service);
		IOObjectRelease(service);
	}
	IOObjectRelease(it);
	return count;
}

static int contains(const uint64_t* ids, int count, uint64_t id)
{
	for (int i = 0; i < count; i++)
	{
		if (ids[i] == id)
			return 1;
	}
	return 0;
}

// Whether matching finds the entry, that is, whether it is a registered service
static int isRegisteredService(io_registry_entry_t entry)
{
	io_service_t service = IOServiceGetMatchingService(kIOMasterPortDefault, IORegistryEntryIDMatching(entryID(entry)));
	if (service == IO_OBJECT_NULL)
		return 0;
	IOObjectRelease(service);
	return 1;
}

// The registry IDs of the registered services above an entry in the IOService plane. The walk ends at an entry with
// more than one parent: which one the matching follows is not visible from here.
static void addAncestors(io_registry_entry_t entry, uint64_t* ids, int* count)
{
	io_iterator_t parents;
	if (IORegistryEntryGetParentIterator(entry, kIOServicePlane, &parents) != KERN_SUCCESS)
		return;
	io_registry_entry_t parent = IOIteratorNext(parents);
	io_registry_entry_t second = IOIteratorNext(parents);
	if (parent != IO_OBJECT_NULL && second == IO_OBJECT_NULL && *count < kMaxAncestors)
	{
		if (isRegisteredService(parent))
			ids[(*count)++] = entryID(parent);
		addAncestors(parent, ids, count);
	}
	if (parent != IO_OBJECT_NULL)
		IOObjectRelease(parent);
	if (second != IO_OBJECT_NULL)
		IOObjectRelease(second);
	IOObjectRelease(parents);
}

static CFMutableDictionaryRef serviceWithParent(CFTypeRef parentMatch)
{
	CFMutableDictionaryRef matching = IOServiceMatching("IOService");
	CFDictionarySetValue(matching, CFSTR(kIOParentMatchKey), parentMatch);
	return matching;
}

int main(void)
{
	static uint64_t all[kMaxServices], found[kMaxServices];
	int allCount = matchingIDs(IOServiceMatching("IOService"), all, kMaxServices);
	CHECK(allCount > 0, "IOServiceMatching(\"IOService\") found no services");
	if (allCount <= 0)
		return 1;

	// A value that is not a dictionary is ignored. IOPMrootDomain is always there and has no matching of its own.
	CFMutableDictionaryRef rootDomain = IOServiceMatching("IOPMrootDomain");
	CFDictionarySetValue(rootDomain, CFSTR(kIOParentMatchKey), CFSTR("not a dictionary"));
	int count = matchingIDs(rootDomain, found, kMaxServices);
	CHECK(count == 1, "IOParentMatch with a string value found IOPMrootDomain %d times", count);

	// The services whose family doesn't refuse the key
	static uint64_t takers[kMaxServices];
	int takerCount = matchingIDs(serviceWithParent(CFSTR("not a dictionary")), takers, kMaxServices);

	// A parent dictionary no service matches: an ID with the top bit set, which no registry entry has
	CFMutableDictionaryRef nobody = IORegistryEntryIDMatching(1ull << 63 | 1);
	count = matchingIDs(serviceWithParent(nobody), found, kMaxServices);
	CFRelease(nobody);
	CHECK(count == 0, "a parent dictionary that matches no service found %d services", count);

	unsigned pairs = 0, nested = 0;
	for (int i = 0; i < allCount; i++)
	{
		if (!contains(takers, takerCount, all[i]))
			continue;
		CFMutableDictionaryRef self = IORegistryEntryIDMatching(all[i]);
		io_service_t service = IOServiceGetMatchingService(kIOMasterPortDefault, self);
		if (service == IO_OBJECT_NULL)
			continue; // gone since the list was made

		// A service is not its own parent
		CFMutableDictionaryRef selfAsParent = IORegistryEntryIDMatching(all[i]);
		count = matchingIDs(serviceWithParent(selfAsParent), found, kMaxServices);
		CFRelease(selfAsParent);
		CHECK(!contains(found, count, all[i]), "service %llu matched itself as its parent", all[i]);

		uint64_t ancestors[kMaxAncestors];
		int ancestorCount = 0;
		addAncestors(service, ancestors, &ancestorCount);

		for (int a = 0; a < ancestorCount; a++)
		{
			pairs++;
			CFMutableDictionaryRef parent = IORegistryEntryIDMatching(ancestors[a]);
			count = matchingIDs(serviceWithParent(parent), found, kMaxServices);
			CFRelease(parent);
			CHECK(contains(found, count, all[i]), "service %llu not found below service %llu", all[i], ancestors[a]);

			// A parent dictionary with a parent match of its own: some service above ancestors[a]
			if (!contains(takers, takerCount, ancestors[a]))
				continue;
			for (int b = 0; b < ancestorCount; b++)
			{
				if (b == a)
					continue;
				CFMutableDictionaryRef middle = IORegistryEntryIDMatching(ancestors[a]);
				CFMutableDictionaryRef top = IORegistryEntryIDMatching(ancestors[b]);
				CFDictionarySetValue(middle, CFSTR(kIOParentMatchKey), top);
				CFRelease(top);

				// Is ancestors[b] above ancestors[a]?
				CFMutableDictionaryRef lookUp = IORegistryEntryIDMatching(ancestors[a]);
				io_service_t middleService = IOServiceGetMatchingService(kIOMasterPortDefault, lookUp);
				uint64_t aboveMiddle[kMaxAncestors];
				int aboveMiddleCount = 0;
				if (middleService != IO_OBJECT_NULL)
				{
					addAncestors(middleService, aboveMiddle, &aboveMiddleCount);
					IOObjectRelease(middleService);
				}
				if (contains(aboveMiddle, aboveMiddleCount, ancestors[b]))
				{
					count = matchingIDs(serviceWithParent(middle), found, kMaxServices);
					CHECK(contains(found, count, all[i]), "service %llu not found below %llu below %llu",
						all[i], ancestors[a], ancestors[b]);
					nested++;
				}
				CFRelease(middle);
			}
		}
		IOObjectRelease(service);
	}

	if (pairs == 0)
		printf("NOTE: no service has another service above it; only the first three checks ran\n");
	else
		printf("checked %u service/parent pairs, %u nested\n", pairs, nested);

	if (failures == 0)
		printf("PASS\n");
	return failures != 0;
}
