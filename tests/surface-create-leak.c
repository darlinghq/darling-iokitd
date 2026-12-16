// Guest test (Darling, iokitd running): IOSurfaceRoot's create selector must not allocate anything that stays.
//
// The create selector answers for surfaces that the IOSurface framework allocates in the client. IOSurfaceRoot
// keeps none of them, and has no working selector that could release one, so asking for many surfaces must not
// grow iokitd. The test sends many create requests, as the framework does for every IOSurfaceCreate, and
// compares the resident size of the iokitd process (found by name, as a process listing does) before and after.
// Prints PASS or the first FAIL; exit status 0 on PASS. Links against Darling's IOKit and CoreFoundation.
#include <CoreFoundation/CoreFoundation.h>
#include <libproc.h>
#include <mach/mach.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef mach_port_t io_object_t, io_iterator_t, io_service_t, io_connect_t;

extern kern_return_t IOMasterPort(mach_port_t, mach_port_t*);
extern CFMutableDictionaryRef IOServiceMatching(const char*);
extern kern_return_t IOServiceGetMatchingServices(mach_port_t, CFDictionaryRef, io_iterator_t*);
extern io_object_t IOIteratorNext(io_iterator_t);
extern kern_return_t IOServiceOpen(io_service_t, task_t, uint32_t, io_connect_t*);
extern kern_return_t IOConnectCallMethod(io_connect_t, uint32_t, const uint64_t*, uint32_t, const void*, size_t, uint64_t*, uint32_t*, void*, size_t*);
extern CFDataRef IOCFSerialize(CFTypeRef, CFOptionFlags);

#define kSerializeBinary 0x00000001
#define kMethodCreate 0
#define kRequests 4000
// The resident size is compared in the units that the process information reports. A server-side object kept
// for each request grows it by more than one unit per request; allocator noise is far below a quarter of one.
#define kAllowedGrowth (kRequests / 4)

static void setNumber(CFMutableDictionaryRef d, const char* key, int value)
{
	CFStringRef k = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8);
	CFNumberRef n = CFNumberCreate(NULL, kCFNumberIntType, &value);
	CFDictionarySetValue(d, k, n);
	CFRelease(k);
	CFRelease(n);
}

static pid_t findIokitd(void)
{
	pid_t pids[4096];
	int bytes = proc_listpids(PROC_ALL_PIDS, 0, pids, sizeof(pids));
	for (int i = 0; i < bytes / (int) sizeof(pid_t); i++) {
		char name[256];
		if (pids[i] > 0 && proc_name(pids[i], name, sizeof(name)) > 0 && strcmp(name, "iokitd") == 0)
			return pids[i];
	}
	return -1;
}

static long long residentSize(pid_t pid)
{
	struct proc_taskinfo info;
	if (proc_pidinfo(pid, PROC_PIDTASKINFO, 0, &info, sizeof(info)) != (int) sizeof(info))
		return -1;
	return (long long) info.pti_resident_size;
}

static void requests(io_connect_t connect, CFDataRef data, int count)
{
	for (int i = 0; i < count; i++) {
		uint8_t reply[3500];
		size_t replyLength = sizeof(reply);
		(void) IOConnectCallMethod(connect, kMethodCreate, NULL, 0, CFDataGetBytePtr(data), CFDataGetLength(data), NULL, NULL, reply, &replyLength);
	}
}

int main(void)
{
	mach_port_t master = MACH_PORT_NULL;
	io_iterator_t iter = MACH_PORT_NULL;
	if (IOMasterPort(MACH_PORT_NULL, &master) != KERN_SUCCESS
		|| IOServiceGetMatchingServices(master, IOServiceMatching("IOSurfaceRoot"), &iter) != KERN_SUCCESS) {
		printf("FAIL: cannot look for IOSurfaceRoot\n");
		return 1;
	}
	io_service_t service = IOIteratorNext(iter);
	io_connect_t connect = MACH_PORT_NULL;
	if (!MACH_PORT_VALID(service) || IOServiceOpen(service, mach_task_self(), 0, &connect) != KERN_SUCCESS) {
		printf("FAIL: IOSurfaceRoot not found or not opened\n");
		return 1;
	}

	pid_t daemon = findIokitd();
	if (daemon < 0 || residentSize(daemon) < 0) {
		printf("FAIL: cannot read the resident size of iokitd (pid %d)\n", (int) daemon);
		return 1;
	}

	CFMutableDictionaryRef props = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	setNumber(props, "IOSurfaceWidth", 64);
	setNumber(props, "IOSurfaceHeight", 64);
	setNumber(props, "IOSurfaceBytesPerElement", 4);
	setNumber(props, "IOSurfacePixelFormat", 0x42475241);
	CFDataRef data = IOCFSerialize(props, kSerializeBinary);
	if (!data) {
		printf("FAIL: IOCFSerialize\n");
		return 1;
	}

	// Warm up the allocator and caches, then measure.
	requests(connect, data, 200);
	long long before = residentSize(daemon);
	requests(connect, data, kRequests);
	long long after = residentSize(daemon);
	printf("iokitd resident size: %lld -> %lld after %d requests\n", before, after, kRequests);
	if (after - before > kAllowedGrowth) {
		printf("FAIL: iokitd grew by %lld units over %d create requests\n", after - before, kRequests);
		return 1;
	}
	printf("PASS\n");
	return 0;
}
