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

/*
 * USB devices of the host, seen through Linux sysfs (/sys/bus/usb/devices)
 * and usbfs (/dev/bus/usb/BBB/DDD).
 *
 * iokitd publishes every host USB device as an IOUSBHostDevice, with an
 * IOUSBHostInterface below it for each interface of the active
 * configuration. This file is the part that talks to the host: it lists the
 * devices and their descriptors from sysfs and performs requests on a device
 * through the usbfs ioctls (linux/usbdevice_fs.h). It has no Darling
 * dependencies and is also built natively on Linux for testing
 * (tests/host-usb.py).
 *
 * Both roots can be changed (HostUSBSetRoots) so that the tests can list a
 * made-up sysfs tree.
 *
 * Opening a device needs read and write access to its usbfs node. Darling
 * never asks for more: a device the user cannot open is still listed (its
 * descriptors come from sysfs, which anyone can read), and opening it fails
 * with EACCES, which the caller reports as kIOReturnNotPrivileged.
 */
#ifndef IOKITD_HOSTUSB_H
#define IOKITD_HOSTUSB_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Speeds, numbered as IOKit's kUSBDeviceSpeed* (IOKit/usb/USB.h). */
enum {
	HostUSBSpeedLow = 0,
	HostUSBSpeedFull = 1,
	HostUSBSpeedHigh = 2,
	HostUSBSpeedSuper = 3,
	HostUSBSpeedSuperPlus = 4,
	HostUSBSpeedSuperPlusBy2 = 5,
};

typedef struct HostUSBDevice {
	char sysname[32];       /* sysfs name, "1-2.3" */
	int busnum, devnum;
	uint32_t locationID;    /* see HostUSBLocationID */
	int speed;              /* HostUSBSpeed* */
	int activeConfiguration; /* bConfigurationValue, 0 if unconfigured */

	/* The device descriptor (USB 2.0 section 9.6.1), fields in host order. */
	uint16_t bcdUSB, idVendor, idProduct, bcdDevice;
	uint8_t bDeviceClass, bDeviceSubClass, bDeviceProtocol, bMaxPacketSize0;
	uint8_t iManufacturer, iProduct, iSerialNumber, bNumConfigurations;

	/* The strings the kernel read when the device was attached, or "". */
	char manufacturer[400], product[400], serial[400]; /* up to 126 characters, in UTF-8 */

	/*
	 * The device descriptor followed by every configuration descriptor with
	 * its interfaces and endpoints (wTotalLength bytes each), as the kernel
	 * keeps them, but with each wTotalLength saying what is there: a device
	 * can claim more than it sends. Owned by the device.
	 */
	uint8_t *descriptors;
	size_t descriptorsLength;
} HostUSBDevice;

typedef struct HostUSBEndpoint {
	uint8_t bEndpointAddress, bmAttributes, bInterval;
	uint16_t wMaxPacketSize;
	/* The SuperSpeed companion descriptor (USB 3.2 section 9.6.7), or 0 */
	uint8_t bMaxBurst, companionAttributes;
	uint16_t wBytesPerInterval;
} HostUSBEndpoint;

#define HOSTUSB_MAX_ENDPOINTS 32

typedef struct HostUSBInterface {
	uint8_t bInterfaceNumber, bAlternateSetting, bNumEndpoints;
	uint8_t bInterfaceClass, bInterfaceSubClass, bInterfaceProtocol, iInterface;
	HostUSBEndpoint endpoints[HOSTUSB_MAX_ENDPOINTS];
	/* The interface descriptor and everything that follows it up to the
	 * next interface descriptor (class and endpoint descriptors). */
	const uint8_t *descriptor;
	size_t descriptorLength;
} HostUSBInterface;

/* Roots used instead of /sys/bus/usb/devices and /dev/bus/usb; NULL keeps
 * the current one. */
void HostUSBSetRoots(const char *sysfsDevices, const char *usbfs);

/*
 * Lists the host's USB devices, root hubs excepted (on macOS the root hub
 * is part of the controller, not a device). Returns the number of devices
 * and stores an array in *devices (free it with HostUSBFreeDevices), or -1
 * with errno set.
 */
int HostUSBListDevices(HostUSBDevice **devices);
void HostUSBFreeDevices(HostUSBDevice *devices, int count);

/* Reads one device by its sysfs name. Returns 0, or -1 with errno set. */
int HostUSBReadDevice(const char *sysname, HostUSBDevice *device);
void HostUSBClearDevice(HostUSBDevice *device);

/*
 * Reads a device's descriptors from its usbfs node, which needs only read
 * access. Fills busnum, devnum, the device descriptor fields and
 * descriptors; the sysfs fields stay empty. Returns 0, or -1 with errno set.
 */
int HostUSBReadNode(int busnum, int devnum, HostUSBDevice *device);

/*
 * Reads the device with that address from sysfs, where the kernel's copy of the
 * descriptors is. Unlike reading the usbfs node, this does not wake a suspended
 * device. Returns 0, or -1 with errno set (ENOENT when there is none).
 */
int HostUSBReadAddress(int busnum, int devnum, HostUSBDevice *device);

/* Whether the device is still attached (its usbfs node exists) */
int HostUSBPresent(int busnum, int devnum);

/*
 * The macOS location ID of a device: the bus number in the top byte, then
 * one hex digit for each port on the way from the root hub (the first port
 * in bits 20-23, the next in 16-19, ...), the remaining digits zero. Ports
 * above 15 and paths deeper than six hubs cannot be represented; the
 * digits that do not fit are left out. "2-1.4" is 0x02140000.
 */
uint32_t HostUSBLocationID(const char *sysname, int busnum);

/*
 * The configuration descriptor with the given index (not value), or NULL.
 * *length gets its wTotalLength.
 */
const uint8_t *HostUSBConfiguration(const HostUSBDevice *device, int index, size_t *length);
/* The configuration descriptor whose bConfigurationValue is value, or NULL. */
const uint8_t *HostUSBConfigurationByValue(const HostUSBDevice *device, int value, size_t *length);

/*
 * Splits a configuration descriptor into its interfaces, one entry per
 * interface and alternate setting, in descriptor order. Fills at most max
 * entries and returns how many there are, which can be more.
 */
int HostUSBInterfaces(const uint8_t *configuration, size_t length, HostUSBInterface *interfaces, int max);
/* The same into an array of the right size; free() it. NULL if there are
 * none or memory runs out. */
HostUSBInterface *HostUSBCopyInterfaces(const uint8_t *configuration, size_t length, int *count);

/*
 * The interfaces a device has a service for: the first alternate setting of
 * each interface number, once (a faulty device can describe one twice).
 * free() the array; NULL if there are none or memory runs out.
 */
HostUSBInterface *HostUSBCopyFirstSettings(const uint8_t *configuration, size_t length, int *count);

/*
 * A product string as a registry entry name, which must fit in size bytes
 * (an io_name_t) and is a component of the entry's path: cut between UTF-8
 * characters, with '_' for '/'.
 */
void HostUSBEntryName(const char *product, char *name, size_t size);

/* --- Requests (all return a negative errno value on failure) ---------- */

/* Opens the device's usbfs node for reading and writing. Returns an fd. */
int HostUSBOpen(const HostUSBDevice *device);

int HostUSBClaimInterface(int fd, unsigned int interface);
int HostUSBReleaseInterface(int fd, unsigned int interface);
int HostUSBSetInterface(int fd, unsigned int interface, unsigned int alternate);
int HostUSBSetConfiguration(int fd, int value);
/* Clears a halt on the device's endpoint; the host's side is reset too */
int HostUSBClearHalt(int fd, uint8_t endpoint);
/* Resets only the host's side of an endpoint (its data toggle) */
int HostUSBResetEndpoint(int fd, uint8_t endpoint);
int HostUSBReset(int fd);

/* --- Asynchronous transfers -------------------------------------------- */

enum {
	HostUSBTransferControl,   /* data starts with the 8-byte setup packet */
	HostUSBTransferBulk,
	HostUSBTransferInterrupt,
};

typedef struct HostUSBAsync {
	void *opaque;      /* the usbfs URB, owned by this file */
	void *context;     /* the caller's */
	int status;        /* 0, or a negative errno value once completed */
	uint32_t actualLength;
} HostUSBAsync;

/*
 * Starts a transfer. The buffer must stay valid until the transfer is
 * reaped. Returns an HostUSBAsync (free it with HostUSBFreeAsync after
 * reaping it), or NULL with errno set.
 */
HostUSBAsync *HostUSBSubmit(int fd, int type, uint8_t endpoint, void *data, uint32_t length, void *context);
/* Asks the kernel to cancel a transfer; it is still reaped, with -ENOENT. */
int HostUSBDiscard(int fd, HostUSBAsync *transfer);
/*
 * Returns a completed transfer, or NULL with errno EAGAIN when none is
 * (wait for the fd to be writable with poll, which usbfs signals for a
 * completed transfer), or NULL with errno ENODEV once the device is gone.
 */
HostUSBAsync *HostUSBReap(int fd);
void HostUSBFreeAsync(HostUSBAsync *transfer);

#ifdef __cplusplus
}
#endif

#endif
