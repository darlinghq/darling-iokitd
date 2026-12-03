// Copyright (C) 2026 Lubos Dolezel
//
// Guest test (Darling, iokitd running): publishing a GPU that Vulkan knows through DarlingGPURegistry, the
// way Metal does for -[MTLDevice registryID], and reading it back the way a WebGPU implementation does.
//
// Metal calls IORegistryEntrySetCFProperties() on the DarlingGPURegistry service with the registry ID of the
// device and the PCI "vendor-id" and "device-id" Vulkan reports. An application then looks the device up with
// IORegistryEntryIDMatching(registryID) and reads both with IORegistryEntrySearchCFProperty() (the entry,
// recursively, then its parents). Checks:
//   - an IOAccelerator with that registry ID exists, whose ID has the top bit set (a 64-bit hash, as Metal's);
//   - "vendor-id" and "device-id" are CFData of 4 little-endian bytes, found by the property search that follows the lookup;
//   - publishing the same GPU again changes nothing: no further IOAccelerator, same ids;
//   - a host GPU without ids is the one that gets published, so IOServiceMatching("IOAccelerator") has one
//     service more only when every GPU already had ids;
//   - a request with a missing registry ID, or an id that is not 4 bytes, is refused with kIOReturnBadArgument
//     and publishes nothing.
// The test leaves the published GPU in iokitd (and the host GPU that took the ids has them until iokitd
// restarts), so run it in a prefix you can discard. Prints PASS or the first FAIL; exit status 0 on PASS.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/IOKitKeys.h>
#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

static const uint64_t kRegistryID = 0xcbf29ce484222325ull;
static const uint32_t kVendorID = 0x5143, kDeviceID = 0x43050a01;

static CFDataRef pciID(uint32_t id)
{
	uint8_t bytes[4] = { id, id >> 8, id >> 16, id >> 24 };
	return CFDataCreate(NULL, bytes, 4);
}

static CFDictionaryRef request(const void* idNumber, CFDataRef vendor, CFDataRef device)
{
	const void* keys[3]; const void* values[3];
	int n = 0;
	if (idNumber) { keys[n] = CFSTR(kIORegistryEntryIDKey); values[n++] = idNumber; }
	if (vendor) { keys[n] = CFSTR("vendor-id"); values[n++] = vendor; }
	if (device) { keys[n] = CFSTR("device-id"); values[n++] = device; }
	return CFDictionaryCreate(NULL, keys, values, n, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
}

static unsigned acceleratorCount(unsigned* withoutIDs)
{
	unsigned n = 0;
	if (withoutIDs) *withoutIDs = 0;
	io_iterator_t it;
	if (IOServiceGetMatchingServices(kIOMasterPortDefault, IOServiceMatching("IOAccelerator"), &it) != KERN_SUCCESS)
		return 0;
	io_service_t s;
	while ((s = IOIteratorNext(it)) != IO_OBJECT_NULL)
	{
		n++;
		CFTypeRef vendor = IORegistryEntryCreateCFProperty(s, CFSTR("vendor-id"), NULL, 0);
		if (withoutIDs && !vendor) (*withoutIDs)++;
		if (vendor) CFRelease(vendor);
		IOObjectRelease(s);
	}
	IOObjectRelease(it);
	return n;
}

// the property search that follows the lookup: the property of the entry, or else of its parents
static void checkID(io_service_t entry, const char* key, uint32_t expected)
{
	CFStringRef name = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8);
	CFTypeRef value = IORegistryEntrySearchCFProperty(entry, kIOServicePlane, name, NULL, kIORegistryIterateRecursively | kIORegistryIterateParents);
	CFRelease(name);
	CHECK(value && CFGetTypeID(value) == CFDataGetTypeID(), "%s is not CFData", key);
	if (!value || CFGetTypeID(value) != CFDataGetTypeID())
	{
		if (value)
			CFRelease(value);
		return;
	}
	CHECK(CFDataGetLength(value) == 4, "%s has %ld bytes", key, (long) CFDataGetLength(value));
	if (CFDataGetLength(value) == 4)
	{
		uint32_t got;
		CFDataGetBytes(value, CFRangeMake(0, 4), (UInt8*) &got);
		CHECK(got == expected, "%s is 0x%x, expected 0x%x", key, got, expected);
	}
	CFRelease(value);
}

int main(void)
{
	io_service_t registry = IOServiceGetMatchingService(kIOMasterPortDefault, IOServiceMatching("DarlingGPURegistry"));
	if (registry == IO_OBJECT_NULL)
	{
		printf("FAIL: no DarlingGPURegistry service\n");
		return 1;
	}

	unsigned withoutIDs;
	unsigned before = acceleratorCount(&withoutIDs);

	// refused requests publish nothing
	CFDataRef vendor = pciID(kVendorID), device = pciID(kDeviceID), short3 = CFDataCreate(NULL, (const UInt8*) "abc", 3);
	int64_t idBits = (int64_t) kRegistryID;
	int64_t zeroBits = 0;
	CFNumberRef idNumber = CFNumberCreate(NULL, kCFNumberSInt64Type, &idBits);
	CFNumberRef zeroNumber = CFNumberCreate(NULL, kCFNumberSInt64Type, &zeroBits);
	CFDictionaryRef noID = request(NULL, vendor, device), shortVendor = request(idNumber, short3, device), noDevice = request(idNumber, vendor, NULL);
	CFDictionaryRef zeroID = request(zeroNumber, vendor, device), boolID = request(kCFBooleanTrue, vendor, device);
	CHECK(IORegistryEntrySetCFProperties(registry, noID) == kIOReturnBadArgument, "a request without a registry ID was not refused");
	CHECK(IORegistryEntrySetCFProperties(registry, shortVendor) == kIOReturnBadArgument, "a 3 byte vendor-id was not refused");
	CHECK(IORegistryEntrySetCFProperties(registry, noDevice) == kIOReturnBadArgument, "a request without device-id was not refused");
	CHECK(IORegistryEntrySetCFProperties(registry, zeroID) == kIOReturnBadArgument, "registry ID 0 was not refused");
	CHECK(IORegistryEntrySetCFProperties(registry, boolID) == kIOReturnBadArgument, "a CFBoolean registry ID was not refused");
	CHECK(acceleratorCount(NULL) == before, "a refused request published a GPU");

	CFDictionaryRef good = request(idNumber, vendor, device);
	CHECK(IORegistryEntrySetCFProperties(registry, good) == KERN_SUCCESS, "publishing failed");

	// the lookup an application does
	io_service_t entry = IOServiceGetMatchingService(kIOMasterPortDefault, IORegistryEntryIDMatching(kRegistryID));
	CHECK(entry != IO_OBJECT_NULL, "no service with registry ID 0x%llx", kRegistryID);
	if (entry != IO_OBJECT_NULL)
	{
		uint64_t id = 0;
		IORegistryEntryGetRegistryEntryID(entry, &id);
		CHECK(id == kRegistryID, "the service has registry ID 0x%llx", id);
		CHECK(IOObjectConformsTo(entry, "IOAccelerator"), "the service is not an IOAccelerator");
		checkID(entry, "vendor-id", kVendorID);
		checkID(entry, "device-id", kDeviceID);
		IOObjectRelease(entry);
	}

	unsigned after = acceleratorCount(NULL);
	CHECK(after == before + (withoutIDs ? 0 : 1), "%u IOAccelerators before (%u without ids), %u after", before, withoutIDs, after);

	// the same GPU again
	CHECK(IORegistryEntrySetCFProperties(registry, good) == KERN_SUCCESS, "publishing again failed");
	CHECK(acceleratorCount(NULL) == after, "publishing the same GPU again added an IOAccelerator");

	// colliding registry ID with different vendor-id must be refused
	CFDataRef otherVendor = pciID(0x10de);
	CFDictionaryRef conflicting = request(idNumber, otherVendor, device);
	CHECK(IORegistryEntrySetCFProperties(registry, conflicting) == kIOReturnBadArgument,
	      "a conflicting vendor-id on the same registry ID was not refused");
	CHECK(acceleratorCount(NULL) == after, "a conflicting publish changed accelerator count");

	IOObjectRelease(registry);
	if (failures)
	{
		printf("FAILED (%d)\n", failures);
		return 1;
	}
	printf("PASS (%u IOAccelerators before, %u after)\n", before, after);
	return 0;
}
