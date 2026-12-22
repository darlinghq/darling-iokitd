/*
 Copyright (C) 2026 Lubos Dolezel

 Guest test: input of a HID device reaches IOKit's IOHIDDevice and IOHIDQueue
 through the shared-memory queues of iokitd. The device is iokitd's built-in
 virtual keyboard, and the test feeds it itself (IOHIDInputDevice.h), so it
 needs no uinput, window server or root.

 Build and run in a Darling shell (-arch x86_64 or arm64 to pick one):

   clang -o iohid-input-report iohid-input-report.c -framework IOKit -framework CoreFoundation
   ./iohid-input-report

 iokitd publishes the built-in keyboard only while it can read no keyboard of
 the host under /dev/input. With another keyboard published instead this prints
 SKIP and exits 0; with no keyboard at all it fails.

 Checked: the input report callback gets the whole report with the A key down
 and then up; the input value callback and an IOHIDQueue get the same two
 values; with A down, IOHIDDeviceGetReportWithCallback calls back once with that
 report; IOHIDDeviceSetProperty of MaxReportBufferCount succeeds.
*/
#include <IOKit/IOKitLib.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/hid/IOHIDQueue.h>
#include <IOKit/hid/IOHIDElement.h>
#include <IOKit/hid/IOHIDValue.h>
#include <CoreFoundation/CoreFoundation.h>
#include <stdio.h>

// IOHIDInputDevice.h of iokitd
#define FEED_CONNECT_TYPE 0x46454544
#define FEED_POST 0
struct feed_value { uint32_t usagePage, usage; int32_t value; };

#define PAGE_KEYBOARD 0x07
#define USAGE_A 0x04
#define REPORT_MAX 64

static int failed;

static void check(int ok, const char* what)
{
	printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok)
		failed = 1;
	fflush(stdout);
}

struct seen
{
	int reports, down, values, queued, gets;
	long value, queuedValue;
	IOReturn getResult;
	CFIndex size, length, getLength; // size is MaxInputReportSize
};

static void inputReport(void* context, IOReturn result, void* sender, IOHIDReportType type, uint32_t reportID,
	uint8_t* report, CFIndex length)
{
	struct seen* s = context;

	s->reports++;
	s->length = length;
	// the byte after the modifiers starts with usage 4
	s->down = length > 1 && (report[1] & 1);
}

static void inputValue(void* context, IOReturn result, void* sender, IOHIDValueRef value)
{
	struct seen* s = context;
	IOHIDElementRef element = IOHIDValueGetElement(value);

	if (IOHIDElementGetUsagePage(element) != PAGE_KEYBOARD || IOHIDElementGetUsage(element) != USAGE_A)
		return;
	s->values++;
	s->value = IOHIDValueGetIntegerValue(value);
}

static void queueAvailable(void* context, IOReturn result, void* sender)
{
	struct seen* s = context;
	IOHIDValueRef value;

	while ((value = IOHIDQueueCopyNextValueWithTimeout((IOHIDQueueRef) sender, 0)))
	{
		s->queued++;
		s->queuedValue = IOHIDValueGetIntegerValue(value);
		CFRelease(value);
	}
}

static void gotReport(void* context, IOReturn result, void* sender, IOHIDReportType type, uint32_t reportID,
	uint8_t* report, CFIndex length)
{
	struct seen* s = context;

	s->gets++;
	s->getResult = result;
	s->getLength = length;
}

static void run(double seconds)
{
	CFRunLoopRunInMode(kCFRunLoopDefaultMode, seconds, false);
}

// Runs the run loop until the three ways of being told have all seen the value, for 5 s at most
static void waitFor(struct seen* s, int down)
{
	for (int i = 0; i < 100; i++)
	{
		if (s->reports && s->length == s->size && s->down == down && s->values && s->value == down && s->queued && s->queuedValue == down)
			return;
		run(0.05);
	}
}

static void key(io_connect_t feed, struct seen* s, int down)
{
	struct feed_value v = { PAGE_KEYBOARD, USAGE_A, down };

	s->reports = s->values = s->queued = 0;
	check(IOConnectCallStructMethod(feed, FEED_POST, &v, sizeof(v), NULL, NULL) == KERN_SUCCESS,
		down ? "feed A down" : "feed A up");
	waitFor(s, down);
	printf("-- A %s\n", down ? "down" : "up");
	check(s->reports && s->length == s->size && s->down == down, "input report callback");
	check(s->values && s->value == down, "input value callback");
	check(s->queued && s->queuedValue == down, "IOHIDQueue");
}

static int number(CFTypeRef v)
{
	int n = -1;
	if (v && CFGetTypeID(v) == CFNumberGetTypeID())
		CFNumberGetValue(v, kCFNumberIntType, &n);
	return n;
}

// The built-in keyboard, and in others the number of other keyboards
static io_service_t builtInKeyboard(int* others)
{
	io_iterator_t it;
	io_service_t service, found = IO_OBJECT_NULL;

	if (IOServiceGetMatchingServices(kIOMasterPortDefault, IOServiceMatching("IOHIDDevice"), &it) != KERN_SUCCESS)
		return IO_OBJECT_NULL;
	while ((service = IOIteratorNext(it)))
	{
		CFTypeRef feed = IORegistryEntryCreateCFProperty(service, CFSTR("DarlingVirtualHIDFeed"), NULL, 0);
		CFTypeRef usage = IORegistryEntryCreateCFProperty(service, CFSTR("PrimaryUsage"), NULL, 0);

		int keyboard = number(usage) == 6;

		if (keyboard && feed == kCFBooleanTrue && !found)
			found = service;
		else
		{
			*others += keyboard;
			IOObjectRelease(service);
		}
		if (feed) CFRelease(feed);
		if (usage) CFRelease(usage);
	}
	IOObjectRelease(it);
	return found;
}

int main(void)
{
	static struct seen s;
	static uint8_t buffer[REPORT_MAX], getBuffer[REPORT_MAX];
	int others = 0;
	io_service_t service = builtInKeyboard(&others);
	io_connect_t feed = IO_OBJECT_NULL;

	if (!service && others)
	{
		printf("SKIP: no built-in keyboard (a keyboard of the host is readable)\n");
		return 0;
	}
	check(service != IO_OBJECT_NULL, "a keyboard is published");
	if (failed)
		return 1;
	IOHIDDeviceRef device = IOHIDDeviceCreate(kCFAllocatorDefault, service);
	check(device && IOHIDDeviceOpen(device, kIOHIDOptionsTypeNone) == kIOReturnSuccess, "open the keyboard");
	check(IOServiceOpen(service, mach_task_self(), FEED_CONNECT_TYPE, &feed) == KERN_SUCCESS, "open the feed");
	if (failed)
		return 1;

	int size = number(IOHIDDeviceGetProperty(device, CFSTR("MaxInputReportSize")));
	check(size > 1 && size <= REPORT_MAX, "MaxInputReportSize");
	if (failed)
		return 1;
	s.size = size;

	IOHIDDeviceScheduleWithRunLoop(device, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
	IOHIDDeviceRegisterInputReportCallback(device, buffer, size, inputReport, &s);
	IOHIDDeviceRegisterInputValueCallback(device, inputValue, &s);

	int page = PAGE_KEYBOARD, usage = USAGE_A;
	CFStringRef keys[] = { CFSTR("UsagePage"), CFSTR("Usage") };
	CFNumberRef numbers[] = { CFNumberCreate(NULL, kCFNumberIntType, &page), CFNumberCreate(NULL, kCFNumberIntType, &usage) };
	CFDictionaryRef matching = CFDictionaryCreate(NULL, (const void**) keys, (const void**) numbers, 2,
		&kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CFArrayRef elements = IOHIDDeviceCopyMatchingElements(device, matching, kIOHIDOptionsTypeNone);
	check(elements && CFArrayGetCount(elements) == 1, "the element of the A key");
	IOHIDQueueRef queue = IOHIDQueueCreate(kCFAllocatorDefault, device, 8, kIOHIDOptionsTypeNone);
	check(queue != NULL, "create a queue");
	if (failed)
		return 1;
	IOHIDQueueAddElement(queue, (IOHIDElementRef) CFArrayGetValueAtIndex(elements, 0));
	IOHIDQueueRegisterValueAvailableCallback(queue, queueAvailable, &s);
	IOHIDQueueScheduleWithRunLoop(queue, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
	IOHIDQueueStart(queue);

	key(feed, &s, 1);

	// while A is down: an empty report would not show it
	CFIndex length = size;
	IOReturn result = IOHIDDeviceGetReportWithCallback(device, kIOHIDReportTypeInput, 0, getBuffer, &length, 1.0,
		gotReport, &s);
	check(result == kIOReturnSuccess, "IOHIDDeviceGetReportWithCallback");
	for (int i = 0; i < 100 && !s.gets; i++)
		run(0.05);
	run(0.5); // a second call would be wrong
	check(s.gets == 1 && s.getResult == kIOReturnSuccess && s.getLength == size && (getBuffer[1] & 1),
		"the report callback is called once with the report");
	key(feed, &s, 0);

	int count = 8;
	CFNumberRef countNumber = CFNumberCreate(NULL, kCFNumberIntType, &count);
	check(IOHIDDeviceSetProperty(device, CFSTR("MaxReportBufferCount"), countNumber), "set MaxReportBufferCount");

	IOHIDQueueStop(queue);
	IOHIDDeviceClose(device, kIOHIDOptionsTypeNone);
	IOServiceClose(feed);
	IOObjectRelease(service);
	printf("%s\n", failed ? "FAIL" : "PASS");
	return failed;
}
