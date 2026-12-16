// Guest test (Darling, iokitd running): what IOSurfaceRoot answers to its create selector.
//
// The IOSurface framework passes the selector a reply buffer and uses the surface that IOSurfaceRoot describes
// in it, if the reply looks complete. IOSurfaceRoot keeps no surfaces and describes none, so it must not answer
// success. A reply left at the buffer's capacity carries stale bytes of the service's
// own stack, which can look like a complete surface description and make the framework use an address that
// belongs to nothing (a later IOSurfaceLock then fails and the base address is NULL). The service is first
// made to leave other data on its stack, by selectors that answer with output.
// Prints PASS or the first FAIL; exit status 0 on PASS. Links against Darling's IOKit and CoreFoundation.
#include <CoreFoundation/CoreFoundation.h>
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

static void setNumber(CFMutableDictionaryRef d, const char* key, int value)
{
	CFStringRef k = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8);
	CFNumberRef n = CFNumberCreate(NULL, kCFNumberIntType, &value);
	CFDictionarySetValue(d, k, n);
	CFRelease(k);
	CFRelease(n);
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

	CFMutableDictionaryRef props = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	setNumber(props, "IOSurfaceWidth", 16);
	setNumber(props, "IOSurfaceHeight", 16);
	setNumber(props, "IOSurfaceBytesPerElement", 4);
	setNumber(props, "IOSurfacePixelFormat", 0x42475241);
	CFDataRef data = IOCFSerialize(props, kSerializeBinary);
	if (!data) {
		printf("FAIL: IOCFSerialize\n");
		return 1;
	}

	for (int round = 0; round < 3; round++) {
		uint8_t reply[3500];
		size_t replyLength = sizeof(reply);
		uint64_t id = 1;
		// A selector with struct output, to leave something on the service's stack.
		(void) IOConnectCallMethod(connect, 4, &id, 1, NULL, 0, NULL, NULL, reply, &replyLength);

		memset(reply, 0xa5, sizeof(reply));
		replyLength = sizeof(reply);
		kern_return_t ret = IOConnectCallMethod(connect, kMethodCreate, NULL, 0, CFDataGetBytePtr(data), CFDataGetLength(data), NULL, NULL, reply, &replyLength);
		// The reply of a failed call is not used by clients; a successful one would have to describe a surface.
		if (ret == KERN_SUCCESS) {
			printf("FAIL: round %d: success (reply of %zu bytes) for a surface that the service keeps nowhere\n", round, replyLength);
			return 1;
		}
	}
	printf("PASS\n");
	return 0;
}
