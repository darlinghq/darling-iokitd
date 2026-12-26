// Copyright (C) 2026 Joshua C
//
// Guest test (Darling, iokitd running; also runs on macOS): an iterator holds a reference to the services it
// still has to hand out.
//
// An iterator from IOServiceGetMatchingServices() keeps its services until the client releases it (it can be
// reset and walked again), and a matching notification keeps each service until the client has fetched it.
// Until then a service that leaves the registry must stay valid, so the iterator holds a reference to it, which
// IOObjectGetKernelRetainCount() shows. The test uses IOPMrootDomain, which is always there, and checks that
//   - its retain count goes up while an iterator over it exists, and back once the iterator is released;
//   - it goes up while a matched notification holds it, and back once the client has fetched it.
// Releases are asynchronous in iokitd, so "back" is polled for up to three seconds.
// Installed baseline: the count does not go up. Candidate: PASS.
// Prints PASS or the first FAIL; exit status 0 on PASS.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <stdio.h>
#include <unistd.h>

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

static uint32_t retainCount(io_object_t object)
{
	return IOObjectGetKernelRetainCount(object);
}

// Waits until the count is back to the baseline; returns the last count seen
static uint32_t waitForCount(io_object_t object, uint32_t baseline)
{
	uint32_t count = retainCount(object);
	for (int i = 0; i < 300 && count != baseline; i++)
	{
		usleep(10000);
		count = retainCount(object);
	}
	return count;
}

static void matched(void* refcon, io_iterator_t iterator)
{
}

int main(void)
{
	io_service_t domain = IOServiceGetMatchingService(kIOMasterPortDefault, IOServiceMatching("IOPMrootDomain"));
	CHECK(domain != IO_OBJECT_NULL, "no IOPMrootDomain");
	if (domain == IO_OBJECT_NULL)
		return 1;
	uint32_t baseline = retainCount(domain);
	CHECK(baseline > 0, "IOObjectGetKernelRetainCount gave 0");

	// A plain iterator
	io_iterator_t it = IO_OBJECT_NULL;
	CHECK(IOServiceGetMatchingServices(kIOMasterPortDefault, IOServiceMatching("IOPMrootDomain"), &it) == KERN_SUCCESS,
		"IOServiceGetMatchingServices failed");
	uint32_t held = retainCount(domain);
	CHECK(held > baseline, "an iterator over IOPMrootDomain holds no reference: %u, before %u", held, baseline);

	// Walking it does not let go: the iterator can be reset
	io_service_t service;
	while ((service = IOIteratorNext(it)) != IO_OBJECT_NULL)
		IOObjectRelease(service);
	held = retainCount(domain);
	CHECK(held > baseline, "a walked iterator let go of IOPMrootDomain: %u, before %u", held, baseline);

	IOObjectRelease(it);
	uint32_t after = waitForCount(domain, baseline);
	CHECK(after == baseline, "a released iterator kept a reference: %u, before %u", after, baseline);

	// A matched notification holds the services that matched when it was made, until they are fetched
	IONotificationPortRef port = IONotificationPortCreate(kIOMasterPortDefault);
	io_iterator_t notification = IO_OBJECT_NULL;
	CHECK(IOServiceAddMatchingNotification(port, kIOMatchedNotification, IOServiceMatching("IOPMrootDomain"),
		matched, NULL, &notification) == KERN_SUCCESS, "IOServiceAddMatchingNotification failed");
	held = retainCount(domain);
	CHECK(held > baseline, "a notification holding IOPMrootDomain holds no reference: %u, before %u", held, baseline);

	int fetched = 0;
	while ((service = IOIteratorNext(notification)) != IO_OBJECT_NULL)
	{
		fetched++;
		IOObjectRelease(service);
	}
	CHECK(fetched == 1, "the notification handed out %d services, expected 1", fetched);
	after = waitForCount(domain, baseline);
	CHECK(after == baseline, "a notification kept a reference to a service it handed out: %u, before %u", after, baseline);

	IOObjectRelease(notification);
	IONotificationPortDestroy(port);
	IOObjectRelease(domain);

	if (failures == 0)
		printf("PASS\n");
	return failures != 0;
}
