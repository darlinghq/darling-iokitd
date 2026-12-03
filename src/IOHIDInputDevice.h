/*
 This file is part of Darling.

 Copyright (C) 2026 Lubos Dolezel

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

#ifndef IOKITD_IOHIDINPUTDEVICE_H
#define IOKITD_IOHIDINPUTDEVICE_H

#include "IOService.h"
#include "IOUserClient.h"
#include "ServiceRegistry.h"
#include "HostInput.h"
#include "IOHIDLibUserClient.h"
#include <set>
#include <utility>
#include <string>
#include <vector>

// The built-in devices (HostInput.h, iokitd_input_describe_virtual) take their
// input from the window system: a process that receives keyboard and pointer
// events of its windows opens a connection of this type to the device and
// posts the values. The connection has one method, kIOHIDVirtualFeedPost,
// whose structure input is an array of IOHIDVirtualFeedValue, taken as one
// frame (one input report, motion adds up within it). The devices carry the
// property kIOHIDVirtualFeedProperty (true), which is how a process finds them.
enum {
	kIOHIDLibConnectTypeFeed = 0x46454544, // "FEED"
	kIOHIDVirtualFeedPost = 0,
};
#define kIOHIDVirtualFeedProperty @"DarlingVirtualHIDFeed"
#define kIOHIDVirtualFeedMaxValues 64

struct IOHIDVirtualFeedValue
{
	uint32_t usagePage;
	uint32_t usage;
	int32_t value;   // pressed (nonzero) or released for keys and buttons, the amount moved for relative axes
};

class IOHIDVirtualFeedClient;

// A keyboard or mouse of the host, published as an IOHIDDevice service while
// the evdev node exists. It carries the properties IOHIDManager matches and
// reads (usage page and usage, vendor and product, transport, location, the
// report descriptor) and holds the current input report, like
// IOHIDGamepadDevice does for game controllers.
//
// Devices come and go: HostInputMonitor looks at /dev/input once a second,
// publishes the keyboards and mice it can read, and unpublishes them when the
// node disappears or reading fails. Without permission to read the nodes
// nothing is published, which is not an error.
class IOHIDInputDevice : public IOService, public IOHIDReportDevice
{
public:
	explicit IOHIDInputDevice(const struct iokitd_input& dev);
	~IOHIDInputDevice();

	const char* className() const override;
	bool conformsTo(const char* className) override;
	NSDictionary* matchingDictionary() override;
	bool matches(NSDictionary* dict) override;
	NSDictionary* getProperties() override;
	IOReturn newUserClient(uint32_t type, IOUserClient** client) override;

	// IOHIDReportDevice
	const std::vector<IOHIDElementDescription>& hidElements() const override { return m_elements; }
	const std::vector<uint8_t>& hidReport() const override { return m_report; }
	const std::vector<uint8_t>* hidOutputReport(uint32_t reportID) const override;
	IOReturn hidSetReport(uint32_t type, uint32_t reportID, const uint8_t* data, size_t length) override;

	// The built-in devices only: applies a frame of values from a window system connection
	IOReturn feedValues(const IOHIDVirtualFeedValue* values, size_t count);
	void addFeedClient(IOHIDVirtualFeedClient* client) { m_feedClients.insert(client); }
	void removeFeedClient(IOHIDVirtualFeedClient* client) { m_feedClients.erase(client); }

	std::string path() const { return m_dev.path; }
	const struct iokitd_input& description() const { return m_dev; }
	const std::vector<uint8_t>& report() const { return m_report; }

	// Starts reading events. Calls onGone() when the device went away.
	void startReading(void (^onGone)(IOHIDInputDevice*));
	void stopReading();

private:
	struct iokitd_input m_dev;
	std::vector<uint8_t> m_report;
	std::vector<uint8_t> m_previous;  // the report before the frame being told
	std::vector<uint8_t> m_leds;      // the LED output report, one byte, if the keyboard has LEDs
	std::vector<IOHIDElementDescription> m_elements;
	NSDictionary* m_properties;
	std::set<IOHIDVirtualFeedClient*> m_feedClients;
	int m_fd = -1;
	dispatch_source_t m_readSource = nullptr;
};

// The connection a window system process feeds a built-in device through
class IOHIDVirtualFeedClient : public IOUserClient
{
public:
	explicit IOHIDVirtualFeedClient(IOHIDInputDevice* device);
	~IOHIDVirtualFeedClient();

	const char* className() const override;
	NSDictionary* matchingDictionary() override;
	IOExternalMethod* getExternalMethodForIndex(UInt32 index) override;
	IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments* arguments) override;

	void deviceGone() { m_device = nullptr; }

private:
	IOHIDInputDevice* m_device;
	// The keys and buttons (page, usage) this connection holds down: a process that goes away with a key down
	// does not leave it down
	std::set<std::pair<uint32_t, uint32_t>> m_held;
};

#endif
