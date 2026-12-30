// Copyright (C) 2026 Lubos Dolezel
//
// Guest test (Darling only, iokitd running): a program may release a service that has terminated before the
// interest notification it registered on it, and a terminated device gives out no user client.
// The first USB device is published again with iokitd's device user client (selectors 0 "open" and
// 3 "publish again", IOUSBHostDevice.h), which neither opens nor resets the host device. With no USB device
// it prints SKIP.
// Before the fix iokitd used the destroyed service when the notification was released, and died or not
// depending on what was in that memory (run iokitd with MallocScribble=1 to see it die every time).
// Prints PASS or the FAIL lines; exit status 0 on PASS, 77 on SKIP.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/IOMessage.h>
#include <mach/mach.h>
#include <stdio.h>
#include <unistd.h>

static int failures, terminated;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

static void interest(void* refcon, io_service_t provider, natural_t type, void* argument)
{
	if (type == kIOMessageServiceIsTerminated)
		terminated++;
}

static io_service_t device(void)
{
	return IOServiceGetMatchingService(kIOMasterPortDefault, IOServiceMatching("IOUSBHostDevice"));
}

int main(void)
{
	IONotificationPortRef port = IONotificationPortCreate(kIOMasterPortDefault);
	CFRunLoopAddSource(CFRunLoopGetCurrent(), IONotificationPortGetRunLoopSource(port), kCFRunLoopDefaultMode);

	for (int round = 0; round < 20 && !failures; round++)
	{
		io_service_t service = device();
		if (!service && round == 0)
		{
			printf("SKIP: no USB devices on this host\n");
			return 77;
		}
		CHECK(service, "round %d: no device, or iokitd does not answer", round);
		if (!service)
			break;
		io_service_t held = device();
		io_object_t notification = 0;
		CHECK(IOServiceAddInterestNotification(port, service, kIOGeneralInterest, interest, NULL, &notification)
			== KERN_SUCCESS, "round %d: no interest notification", round);

		io_connect_t connect = 0;
		CHECK(IOServiceOpen(service, mach_task_self(), 0, &connect) == KERN_SUCCESS, "round %d: no user client", round);
		CHECK(IOConnectCallScalarMethod(connect, 0, NULL, 0, NULL, NULL) == KERN_SUCCESS, "round %d: open", round);
		terminated = 0;
		CHECK(IOConnectCallScalarMethod(connect, 3, NULL, 0, NULL, NULL) == KERN_SUCCESS, "round %d: publish again", round);
		for (int i = 0; i < 100 && !terminated; i++)
			CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, false);
		CHECK(terminated == 1, "round %d: terminated %d times", round, terminated);
		IOServiceClose(connect);

		io_connect_t late = 0;
		kern_return_t result = IOServiceOpen(held, mach_task_self(), 0, &late);
		CHECK(result != KERN_SUCCESS, "round %d: a terminated device gave a user client", round);
		if (result == KERN_SUCCESS)
			IOServiceClose(late);

		// The service first: iokitd destroys it while the notification exists
		IOObjectRelease(held);
		IOObjectRelease(service);
		usleep(200000);
		IOObjectRelease(notification);
		usleep(50000);
	}

	IONotificationPortDestroy(port);
	printf(failures ? "FAIL\n" : "PASS\n");
	return failures != 0;
}
