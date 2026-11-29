/*
 This file is part of Darling.

 Copyright (C) 2026 Darling Developers

 Darling is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 Darling is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with Darling.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "IOPlatformExpertDevice.h"
#import <Foundation/NSString.h>
#import <Foundation/NSData.h>
#import <Foundation/NSDictionary.h>
#include <IOKit/IOKitKeys.h>
// x86Sim: darlingserver has no platform identity call (upstream's get_platform_identity RPC is not merged):
// no serial number, product name or board id are published
typedef struct { char serial_number[64]; char product_name[64]; char board_id[64]; } dserver_platform_identity_t;
#include <os/log.h>
#include <sys/sysctl.h>
#include <uuid/uuid.h>
#include <unistd.h>
#include <cstring>
#include <string>

// Device tree strings are NUL-terminated CFData. Some are padded with NULs to a minimum
// length, as macOS pads serial-number to 32 bytes.
static NSData* deviceTreeString(const char* string, size_t minimumLength = 0)
{
	size_t length = strlen(string) + 1;
	NSMutableData* data = [NSMutableData dataWithBytes: string length: length];
	if (length < minimumLength)
		[data increaseLengthBy: minimumLength - length];
	return data;
}

static std::string sysctlString(const char* name)
{
	char buffer[256];
	size_t length = sizeof(buffer);
	if (sysctlbyname(name, buffer, &length, NULL, 0) != 0 || length == 0)
		return std::string();
	buffer[sizeof(buffer) - 1] = '\0';
	return buffer;
}

static NSDictionary* platformProperties()
{
	NSMutableDictionary* properties = [NSMutableDictionary dictionary];
	dserver_platform_identity_t identity;
	memset(&identity, 0, sizeof(identity));

	properties[@"manufacturer"] = deviceTreeString("Apple Inc.");

	// the model is what sysctl hw.model reports, as on macOS
	std::string model = sysctlString("hw.model");
	if (!model.empty())
		properties[@"model"] = deviceTreeString(model.c_str());

	// x86Sim: the SoC's platform name of an Apple silicon Mac's device tree root (the M1 reference Mac's "t8103",
	// padded to 32 bytes as there), as the ane node below. The simulator's libMobileGestalt answers HardwarePlatform from
	// it; without it the answer was NULL, and SiriTTS (NeuralTTSUtils::is_ane_available: HasAppleNeuralEngine, then
	// CFStringCompare(HardwarePlatform, "t8006")) crashed assistantd and sirittsd at every start, so Siri never came up.
	properties[@"platform-name"] = deviceTreeString("t8103", 32);

	// the platform UUID is what gethostuuid() reports, as on macOS
	uuid_t uuid;
	struct timespec wait = { 0, 0 };
	if (gethostuuid(uuid, &wait) == 0)
	{
		uuid_string_t text;
		uuid_unparse_upper(uuid, text);
		properties[@kIOPlatformUUIDKey] = [NSString stringWithUTF8String: text];
	}

	if (identity.serial_number[0] != '\0')
	{
		properties[@kIOPlatformSerialNumberKey] = [NSString stringWithUTF8String: identity.serial_number];
		properties[@"serial-number"] = deviceTreeString(identity.serial_number, 32);
	}

#if defined(__x86_64__) || defined(__i386__)
	// On Intel Macs, the product name (the model identifier) and the "Mac-" board ID are
	// properties of the platform expert device. Apple silicon Macs publish them elsewhere
	// and in another form, which this service does not model.
	if (identity.product_name[0] != '\0')
		properties[@"product-name"] = deviceTreeString(identity.product_name);
	if (identity.board_id[0] != '\0')
		properties[@"board-id"] = deviceTreeString(identity.board_id);
#endif

	return properties;
}

IOPlatformExpertDevice::IOPlatformExpertDevice()
{
	// read once: the identity is fixed for the lifetime of the process anyway
	m_properties = [platformProperties() retain];
}

const char* IOPlatformExpertDevice::className() const
{
	return "IOPlatformExpertDevice";
}

NSDictionary* IOPlatformExpertDevice::matchingDictionary()
{
	return @{
		@"IOProviderClass": @"IOPlatformExpertDevice",
		@"IOClass": @"IOPlatformExpertDevice",
	};
}

NSDictionary* IOPlatformExpertDevice::getProperties()
{
	return m_properties;
}

// x86Sim: a device tree node with fixed properties (no service of its own)
class IODeviceTreeNode : public IORegistryEntry
{
public:
	IODeviceTreeNode(NSDictionary* properties) : m_properties([properties retain]) {}
	const char* className() const override { return "IORegistryEntry"; }
	NSDictionary* getProperties() override { return m_properties; }
private:
	NSDictionary* m_properties;
};

void IOPlatformExpertDevice::registerSelf(ServiceRegistry* targetServiceRegistry)
{
	static IOPlatformExpertDevice* device = new IOPlatformExpertDevice;

	targetServiceRegistry->registerService(device);

	// the entry is named after the model, as the root's platform child is on Intel Macs
	NSData* model = device->m_properties[@"model"];
	std::string name = model ? (const char*) [model bytes] : "IOPlatformExpertDevice";
	device->registerInPlane(kIOServicePlane, name.c_str(), IORegistryEntry::root());

	// x86Sim: the Neural Engine node of an Apple silicon Mac's device tree (IODeviceTree:/arm-io/ane), with only its
	// "ane-type" (the M1 reference Mac's value, <40000000>). Apple's simulators run on Apple silicon Macs only, and the
	// simulator's libMobileGestalt answers HasAppleNeuralEngine from the host's registry: ane-type > 0, searched
	// recursively below IOPlatformExpertDevice in the IODeviceTree plane. Without it, Vision chose its Espresso person
	// segmentation model instead of the E5RT one Apple's simulator picks, and VNGeneratePersonSegmentationRequest
	// failed with VNErrorInternalError (9) where Apple's gives E5RT's "not supported" (1). The simulator never runs on
	// the Neural Engine either way (its E5RT is a stub; ANE contexts fall back to MPS / CPU).
	static IODeviceTreeNode* armIO = new IODeviceTreeNode(@{});
	uint32_t aneType = 0x40;
	static IODeviceTreeNode* ane = new IODeviceTreeNode(@{
		@"ane-type": [NSData dataWithBytes: &aneType length: sizeof(aneType)],
	});
	device->registerInPlane(kIODeviceTreePlane, "device-tree", IORegistryEntry::root());
	armIO->registerInPlane(kIODeviceTreePlane, "arm-io", device);
	ane->registerInPlane(kIODeviceTreePlane, "ane", armIO);
}
