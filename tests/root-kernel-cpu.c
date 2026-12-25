// Copyright (C) 2026 Darling Developers
// CFLAGS: -framework CoreFoundation -framework IOKit
//
// Guest test (Darling, iokitd running; also runs on macOS): the registry root
// publishes OSKernelCPUType and OSKernelCPUSubtype as 32-bit integer CFNumbers
// matching the running architecture, and OSKextGetRunningKernelArchitecture()
// resolves them instead of returning "unknown".
// Prints PASS or FAIL.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/kext/OSKext.h>
#include <mach/machine.h>
#include <mach-o/arch.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#if defined(__x86_64__)
static const int32_t kExpectedCPUType = CPU_TYPE_X86_64;
static const int32_t kExpectedCPUSubtype = CPU_SUBTYPE_X86_64_ALL;
static const char* kExpectedArchName = "x86_64";
#elif defined(__arm64__) || defined(__aarch64__)
static const int32_t kExpectedCPUType = CPU_TYPE_ARM64;
static const int32_t kExpectedCPUSubtype = CPU_SUBTYPE_ARM64_ALL;
static const char* kExpectedArchName = "arm64";
#elif defined(__i386__)
static const int32_t kExpectedCPUType = CPU_TYPE_I386;
static const int32_t kExpectedCPUSubtype = CPU_SUBTYPE_I386_ALL;
static const char* kExpectedArchName = "i386";
#else
#error Unsupported architecture
#endif

static int failures;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); failures++; } } while (0)

static void checkCFNumber(CFTypeRef obj, const char* label, int32_t expected)
{
	CHECK(obj != NULL, "%s is NULL", label);
	if (!obj)
		return;
	CHECK(CFGetTypeID(obj) == CFNumberGetTypeID(), "%s is not a CFNumber (typeID=%lu)",
	      label, (unsigned long) CFGetTypeID(obj));
	if (CFGetTypeID(obj) != CFNumberGetTypeID())
		return;
	CFNumberRef num = (CFNumberRef) obj;
	CHECK(!CFNumberIsFloatType(num), "%s is a float CFNumber", label);
	CHECK(CFNumberGetByteSize(num) == 4, "%s byte size is %ld, want 4",
	      label, (long) CFNumberGetByteSize(num));
	int32_t value = 0;
	CHECK(CFNumberGetValue(num, kCFNumberSInt32Type, &value), "%s CFNumberGetValue failed", label);
	CHECK(value == expected, "%s=%d, want %d", label, value, expected);
}

static void checkRawProperty(io_registry_entry_t root, const char* key, int32_t expected)
{
	io_struct_inband_t buf;
	uint32_t size = sizeof(buf);
	memset(buf, 0x55, sizeof(buf));
	kern_return_t kr = IORegistryEntryGetProperty(root, key, buf, &size);
	CHECK(kr == KERN_SUCCESS, "IORegistryEntryGetProperty(%s) kr=%#x", key, kr);
	if (kr != KERN_SUCCESS)
		return;
	CHECK(size == 4, "IORegistryEntryGetProperty(%s) size=%u, want 4", key, size);
	if (size != 4)
		return;
	uint32_t raw = (uint32_t)(uint8_t)buf[0]
		| ((uint32_t)(uint8_t)buf[1] << 8)
		| ((uint32_t)(uint8_t)buf[2] << 16)
		| ((uint32_t)(uint8_t)buf[3] << 24);
	CHECK((int32_t)raw == expected, "IORegistryEntryGetProperty(%s)=%d, want %d",
	      key, (int32_t)raw, expected);
}

int main(void)
{
	io_registry_entry_t root = IORegistryGetRootEntry(kIOMasterPortDefault);
	CHECK(root != IO_OBJECT_NULL, "IORegistryGetRootEntry returned IO_OBJECT_NULL");
	if (root == IO_OBJECT_NULL)
	{
		printf("FAIL\n");
		return 1;
	}

	CFTypeRef typeProp = IORegistryEntryCreateCFProperty(root, CFSTR("OSKernelCPUType"), kCFAllocatorDefault, 0);
	checkCFNumber(typeProp, "CreateCFProperty(OSKernelCPUType)", kExpectedCPUType);
	if (typeProp)
		CFRelease(typeProp);

	CFTypeRef subtypeProp = IORegistryEntryCreateCFProperty(root, CFSTR("OSKernelCPUSubtype"), kCFAllocatorDefault, 0);
	checkCFNumber(subtypeProp, "CreateCFProperty(OSKernelCPUSubtype)", kExpectedCPUSubtype);
	if (subtypeProp)
		CFRelease(subtypeProp);

	CFMutableDictionaryRef props = NULL;
	kern_return_t kr = IORegistryEntryCreateCFProperties(root, &props, kCFAllocatorDefault, 0);
	CHECK(kr == KERN_SUCCESS && props != NULL, "CreateCFProperties kr=%#x props=%p", kr, (void*)props);
	if (props)
	{
		checkCFNumber(CFDictionaryGetValue(props, CFSTR("OSKernelCPUType")),
		              "CreateCFProperties[OSKernelCPUType]", kExpectedCPUType);
		checkCFNumber(CFDictionaryGetValue(props, CFSTR("OSKernelCPUSubtype")),
		              "CreateCFProperties[OSKernelCPUSubtype]", kExpectedCPUSubtype);
		CFRelease(props);
	}

	checkRawProperty(root, "OSKernelCPUType", kExpectedCPUType);
	checkRawProperty(root, "OSKernelCPUSubtype", kExpectedCPUSubtype);

	const NXArchInfo* arch = OSKextGetRunningKernelArchitecture();
	CHECK(arch != NULL, "OSKextGetRunningKernelArchitecture returned NULL");
	if (arch)
	{
		CHECK(arch->name != NULL && strcmp(arch->name, kExpectedArchName) == 0,
		      "OSKextGetRunningKernelArchitecture name=%s, want %s",
		      arch->name ? arch->name : "(null)", kExpectedArchName);
		CHECK(arch->cputype == kExpectedCPUType,
		      "OSKextGetRunningKernelArchitecture cputype=%d, want %d",
		      arch->cputype, kExpectedCPUType);
		CHECK(arch->cpusubtype == kExpectedCPUSubtype,
		      "OSKextGetRunningKernelArchitecture cpusubtype=%d, want %d",
		      arch->cpusubtype, kExpectedCPUSubtype);
	}

	IOObjectRelease(root);
	printf("%s\n", failures ? "FAIL" : "PASS");
	return failures != 0;
}
