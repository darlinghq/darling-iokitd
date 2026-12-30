// Copyright (C) 2026 Joshua C
//
// Guest test (Darling, iokitd running; also runs on macOS): the host's USB devices in the IOKit registry, without
// opening any device and without the IOUSBLib plug-in. For each IOUSBHostDevice:
//   - its idVendor and idProduct are also found under the old class name, IOUSBDevice (on some Macs that is an
//     object of its own);
//   - it carries idVendor, idProduct, locationID, sessionID and "USB Address" as numbers;
//   - matching by its idVendor and idProduct finds it, and matching by a product ID next to it does not;
//   - each IOUSBHostInterface below it repeats the device's idVendor and idProduct and has a bInterfaceNumber no
//     other interface of the device has.
// Every interface has to lie below one of the devices. With no USB device on the host it prints SKIP.
// Before the devices were published: always SKIP. After: PASS with a device plugged in.
// Prints PASS or the FAIL lines; exit status 0 on PASS, 77 on SKIP.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <stdio.h>

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

static int64_t number(io_service_t service, CFStringRef key, int* found)
{
	CFTypeRef value = IORegistryEntryCreateCFProperty(service, key, NULL, 0);
	int64_t n = 0;
	*found = value && CFGetTypeID(value) == CFNumberGetTypeID() && CFNumberGetValue(value, kCFNumberSInt64Type, &n);
	if (value)
		CFRelease(value);
	return n;
}

static uint64_t entryID(io_registry_entry_t entry)
{
	uint64_t id = 0;
	IORegistryEntryGetRegistryEntryID(entry, &id);
	return id;
}

static void setNumber(CFMutableDictionaryRef dictionary, CFStringRef key, int32_t n)
{
	CFNumberRef value = CFNumberCreate(NULL, kCFNumberSInt32Type, &n);
	CFDictionarySetValue(dictionary, key, value);
	CFRelease(value);
}

// The number of services found, and whether the one with this registry ID is among them. Consumes the dictionary.
static int count(CFMutableDictionaryRef matching, uint64_t id, int* found)
{
	io_iterator_t iterator;
	*found = 0;
	if (IOServiceGetMatchingServices(kIOMasterPortDefault, matching, &iterator) != KERN_SUCCESS)
		return -1;
	int n = 0;
	io_service_t service;
	while ((service = IOIteratorNext(iterator)))
	{
		n++;
		if (entryID(service) == id)
			*found = 1;
		IOObjectRelease(service);
	}
	IOObjectRelease(iterator);
	return n;
}

static CFMutableDictionaryRef matchingProduct(const char* className, int32_t vendor, int32_t product)
{
	CFMutableDictionaryRef matching = IOServiceMatching(className);
	setNumber(matching, CFSTR("idVendor"), vendor);
	setNumber(matching, CFSTR("idProduct"), product);
	return matching;
}

// Checks one device; returns the number of its interfaces
static int checkDevice(io_service_t device)
{
	int hasVendor, hasProduct, has;
	uint64_t id = entryID(device);
	int64_t vendor = number(device, CFSTR("idVendor"), &hasVendor);
	int64_t product = number(device, CFSTR("idProduct"), &hasProduct);
	CHECK(hasVendor && hasProduct, "device without idVendor or idProduct");
	number(device, CFSTR("locationID"), &has);
	CHECK(has, "device without locationID");
	number(device, CFSTR("sessionID"), &has);
	CHECK(has, "device without sessionID");
	number(device, CFSTR("USB Address"), &has);
	CHECK(has, "device without USB Address");

	int found;
	CHECK(count(matchingProduct("IOUSBDevice", (int32_t) vendor, (int32_t) product), id, &found) > 0,
		"%04x:%04x not found as IOUSBDevice", (int) vendor, (int) product);
	count(matchingProduct("IOUSBHostDevice", (int32_t) vendor, (int32_t) product), id, &found);
	CHECK(found, "%04x:%04x not found by its IDs", (int) vendor, (int) product);
	count(matchingProduct("IOUSBHostDevice", (int32_t) vendor, (int32_t) product ^ 1), id, &found);
	CHECK(!found, "%04x:%04x found by another product ID", (int) vendor, (int) product);

	io_iterator_t iterator;
	if (IORegistryEntryGetChildIterator(device, kIOServicePlane, &iterator) != KERN_SUCCESS)
	{
		CHECK(0, "no iterator over what lies below the device");
		return 0;
	}

	int interfaces = 0;
	unsigned char seen[256] = { 0 };
	io_service_t interface;
	while ((interface = IOIteratorNext(iterator)))
	{
		if (!IOObjectConformsTo(interface, "IOUSBHostInterface"))
		{
			IOObjectRelease(interface);
			continue;
		}
		interfaces++;
		int64_t n = number(interface, CFSTR("bInterfaceNumber"), &has);
		CHECK(has && n >= 0 && n < 256 && !seen[n & 0xff], "bInterfaceNumber missing or used twice");
		seen[n & 0xff] = 1;
		CHECK(number(interface, CFSTR("idVendor"), &has) == vendor && has, "idVendor of interface %d", (int) n);
		CHECK(number(interface, CFSTR("idProduct"), &has) == product && has, "idProduct of interface %d", (int) n);
		IOObjectRelease(interface);
	}
	IOObjectRelease(iterator);
	return interfaces;
}

int main(void)
{
	io_iterator_t iterator;
	if (IOServiceGetMatchingServices(kIOMasterPortDefault, IOServiceMatching("IOUSBHostDevice"), &iterator) != KERN_SUCCESS)
	{
		printf("FAIL: matching IOUSBHostDevice failed\n");
		return 1;
	}
	int devices = 0, interfaces = 0;
	io_service_t device;
	while ((device = IOIteratorNext(iterator)))
	{
		devices++;
		interfaces += checkDevice(device);
		IOObjectRelease(device);
	}
	IOObjectRelease(iterator);

	int unused;
	int all = count(IOServiceMatching("IOUSBHostInterface"), 0, &unused);
	CHECK(all == interfaces, "%d interfaces, %d below a device", all, interfaces);
	if (!failures && !devices)
	{
		printf("SKIP: no USB devices on this host\n");
		return 77;
	}
	printf("%d devices, %d interfaces\n%s\n", devices, interfaces, failures ? "FAIL" : "PASS");
	return failures != 0;
}
