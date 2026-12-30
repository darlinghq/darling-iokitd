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

#include "HostUSB.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

/*
 * The usbfs ABI (linux/usbdevice_fs.h). Spelled out here, with the Linux
 * ioctl encoding, because the file is built for Darwin as well; Darling
 * passes ioctls it does not know to Linux unchanged. The structures use the
 * process's pointer size and the ioctl numbers include their size, so a 32-bit
 * process goes through Linux's 32-bit compatibility ioctls.
 */
#define LINUX_IOC_WRITE 1u
#define LINUX_IOC_READ 2u
#define LINUX_IOC(dir, type, nr, size) \
	(((unsigned long)(dir) << 30) | ((unsigned long)(size) << 16) | ((unsigned long)(type) << 8) | (unsigned long)(nr))
#define LINUX_IO(nr) LINUX_IOC(0, 'U', nr, 0)
#define LINUX_IOR(nr, size) LINUX_IOC(LINUX_IOC_READ, 'U', nr, size)
#define LINUX_IOW(nr, size) LINUX_IOC(LINUX_IOC_WRITE, 'U', nr, size)
#define LINUX_IOWR(nr, size) LINUX_IOC(LINUX_IOC_READ | LINUX_IOC_WRITE, 'U', nr, size)

struct hostusb_setinterface {
	unsigned int interface, altsetting;
};

struct hostusb_urb {
	unsigned char type, endpoint;
	int status;
	unsigned int flags;
	void *buffer;
	int buffer_length, actual_length, start_frame;
	int number_of_packets;
	int error_count;
	unsigned int signr;
	void *usercontext;
};

#define HOSTUSB_URB_TYPE_INTERRUPT 1
#define HOSTUSB_URB_TYPE_CONTROL 2
#define HOSTUSB_URB_TYPE_BULK 3

#define HOSTUSB_RESETEP LINUX_IOR(3, sizeof(unsigned int))
#define HOSTUSB_SETINTERFACE LINUX_IOR(4, sizeof(struct hostusb_setinterface))
#define HOSTUSB_SETCONFIGURATION LINUX_IOR(5, sizeof(unsigned int))
#define HOSTUSB_SUBMITURB LINUX_IOR(10, sizeof(struct hostusb_urb))
#define HOSTUSB_DISCARDURB LINUX_IO(11)
#define HOSTUSB_REAPURBNDELAY LINUX_IOW(13, sizeof(void *))
#define HOSTUSB_CLAIMINTERFACE LINUX_IOR(15, sizeof(unsigned int))
#define HOSTUSB_RELEASEINTERFACE LINUX_IOR(16, sizeof(unsigned int))
#define HOSTUSB_RESET LINUX_IO(20)
#define HOSTUSB_CLEAR_HALT LINUX_IOR(21, sizeof(unsigned int))

/* Descriptor types (USB 2.0 table 9-5) */
#define DT_DEVICE 1
#define DT_CONFIGURATION 2
#define DT_INTERFACE 4
#define DT_ENDPOINT 5
#define DT_ENDPOINT_COMPANION 0x30	/* USB 3.2 table 9-6 */

#define DEVICE_DESCRIPTOR_SIZE 18
#define CONFIGURATION_DESCRIPTOR_SIZE 9

/*
 * Under Darling the host's root is at /Volumes/SystemRoot; natively (the
 * tests) it is /. The first root that exists is used.
 */
static const char *const kSysfsRoots[] = { "/Volumes/SystemRoot/sys/bus/usb/devices", "/sys/bus/usb/devices" };
static const char *const kUsbfsRoots[] = { "/Volumes/SystemRoot/dev/bus/usb", "/dev/bus/usb" };

static char sysfs_root[512];
static char usbfs_root[512];

static void pick_root(char *root, size_t size, const char *const *candidates, size_t count)
{
	if (root[0])
		return;
	for (size_t i = 0; i < count; i++) {
		if (access(candidates[i], F_OK) == 0) {
			snprintf(root, size, "%s", candidates[i]);
			return;
		}
	}
	snprintf(root, size, "%s", candidates[count - 1]);
}

/* The roots are picked once, from whichever thread gets there first */
static pthread_mutex_t roots_lock = PTHREAD_MUTEX_INITIALIZER;

static void pick_roots(void)
{
	pthread_mutex_lock(&roots_lock);
	pick_root(sysfs_root, sizeof(sysfs_root), kSysfsRoots, sizeof(kSysfsRoots) / sizeof(kSysfsRoots[0]));
	pick_root(usbfs_root, sizeof(usbfs_root), kUsbfsRoots, sizeof(kUsbfsRoots) / sizeof(kUsbfsRoots[0]));
	pthread_mutex_unlock(&roots_lock);
}

void HostUSBSetRoots(const char *sysfsDevices, const char *usbfs)
{
	pthread_mutex_lock(&roots_lock);
	if (sysfsDevices)
		snprintf(sysfs_root, sizeof(sysfs_root), "%s", sysfsDevices);
	if (usbfs)
		snprintf(usbfs_root, sizeof(usbfs_root), "%s", usbfs);
	pthread_mutex_unlock(&roots_lock);
}

static uint16_t le16(const uint8_t *p)
{
	return (uint16_t) (p[0] | (p[1] << 8));
}

/* Reads a sysfs attribute into buf, without the trailing newline. Returns
 * the length, or -1. */
static int read_attribute(const char *sysname, const char *name, char *buf, size_t size)
{
	char path[1024];
	pick_roots();
	snprintf(path, sizeof(path), "%s/%s/%s", sysfs_root, sysname, name);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	ssize_t n = read(fd, buf, size - 1);
	close(fd);
	if (n < 0)
		return -1;
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == ' '))
		n--;
	buf[n] = '\0';
	return (int) n;
}

static int read_number(const char *sysname, const char *name, int base, long *value)
{
	char buf[64], *end;
	if (read_attribute(sysname, name, buf, sizeof(buf)) <= 0)
		return -1;
	errno = 0;
	*value = strtol(buf, &end, base);
	if (errno != 0 || end == buf)
		return -1;
	return 0;
}

/* The sysfs "speed" attribute is the signalling rate in Mb/s. */
static int parse_speed(const char *text)
{
	double mbps = strtod(text, NULL);
	if (mbps <= 1.5)
		return HostUSBSpeedLow;
	if (mbps <= 12)
		return HostUSBSpeedFull;
	if (mbps <= 480)
		return HostUSBSpeedHigh;
	if (mbps <= 5000)
		return HostUSBSpeedSuper;
	if (mbps <= 10000)
		return HostUSBSpeedSuperPlus;
	return HostUSBSpeedSuperPlusBy2;
}

/* A device (not an interface "1-2:1.0" or a root hub "usb1") is named
 * "<bus>-<port>[.<port>...]". */
static int is_device_name(const char *name)
{
	const char *p = name;
	if (*p < '0' || *p > '9')
		return 0;
	while (*p >= '0' && *p <= '9')
		p++;
	if (*p++ != '-')
		return 0;
	if (*p < '0' || *p > '9')
		return 0;
	for (; *p; p++) {
		if (!((*p >= '0' && *p <= '9') || *p == '.'))
			return 0;
	}
	return p[-1] != '.';
}

uint32_t HostUSBLocationID(const char *sysname, int busnum)
{
	uint32_t id = ((uint32_t) busnum & 0xff) << 24;
	const char *p = strchr(sysname, '-');
	int shift = 20;
	if (!p)
		return id;
	p++;
	while (*p && shift >= 0) {
		char *end;
		long port = strtol(p, &end, 10);
		if (end == p)
			break;
		if (port > 15)
			break;
		id |= (uint32_t) port << shift;
		shift -= 4;
		p = end;
		if (*p == '.')
			p++;
	}
	return id;
}

static int is_configuration(const uint8_t *d, size_t available)
{
	return available >= CONFIGURATION_DESCRIPTOR_SIZE && d[1] == DT_CONFIGURATION
		&& d[0] >= CONFIGURATION_DESCRIPTOR_SIZE;
}

/*
 * A device can claim a longer configuration than it sends (or than is
 * well-formed), and the kernel leaves its wTotalLength alone. The sysfs file
 * then goes on with the next configuration where this one ends; the usbfs
 * node goes on where wTotalLength says, and does not write the bytes between.
 * This closes such gaps and corrects wTotalLength. Returns the new length.
 */
static size_t correct_total_lengths(uint8_t *data, size_t length)
{
	size_t offset = data[0] > DEVICE_DESCRIPTOR_SIZE ? data[0] : DEVICE_DESCRIPTOR_SIZE;
	while (offset < length && is_configuration(data + offset, length - offset)) {
		uint8_t *c = data + offset;
		size_t available = length - offset;
		size_t claimed = le16(c + 2);
		int leads_on = claimed >= c[0] && (claimed == available
				|| (claimed < available && is_configuration(c + claimed, available - claimed)));
		size_t limit = leads_on ? claimed : available;
		if (limit > 0xffff)
			limit = 0xffff;

		size_t end = c[0];
		while (end + 2 <= limit && c[end] >= 2 && c[end] <= limit - end
				&& (leads_on || !is_configuration(c + end, available - end)))
			end += c[end];
		if (end > limit)
			end = limit;
		if (leads_on && end < claimed) {
			memmove(c + end, c + claimed, available - claimed);
			length -= claimed - end;
		}
		c[2] = (uint8_t) end;
		c[3] = (uint8_t) (end >> 8);
		offset += end;
	}
	return length;
}

/* Reads a whole descriptors file: the device descriptor, then every
 * configuration. */
static int read_descriptor_file(const char *path, uint8_t **data, size_t *length)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;

	size_t capacity = 4096, used = 0;
	/* Zeroed, as a read can skip bytes (see above) */
	uint8_t *buf = calloc(1, capacity);
	if (!buf) {
		close(fd);
		return -1;
	}
	for (;;) {
		if (used == capacity) {
			/* A device may describe up to 255 configurations of 64 KiB. */
			if (capacity >= (16u << 20))
				break;
			uint8_t *bigger = realloc(buf, capacity * 2);
			if (!bigger)
				break;
			buf = bigger;
			memset(buf + capacity, 0, capacity);
			capacity *= 2;
		}
		ssize_t n = read(fd, buf + used, capacity - used);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		used += (size_t) n;
	}
	close(fd);

	if (used < DEVICE_DESCRIPTOR_SIZE || buf[1] != DT_DEVICE) {
		free(buf);
		errno = EINVAL;
		return -1;
	}
	*data = buf;
	*length = correct_total_lengths(buf, used);
	return 0;
}

/* Fills the fields of the device descriptor from device->descriptors. */
static void parse_device_descriptor(HostUSBDevice *device)
{
	const uint8_t *d = device->descriptors;
	device->bcdUSB = le16(d + 2);
	device->bDeviceClass = d[4];
	device->bDeviceSubClass = d[5];
	device->bDeviceProtocol = d[6];
	device->bMaxPacketSize0 = d[7];
	device->idVendor = le16(d + 8);
	device->idProduct = le16(d + 10);
	device->bcdDevice = le16(d + 12);
	device->iManufacturer = d[14];
	device->iProduct = d[15];
	device->iSerialNumber = d[16];
	device->bNumConfigurations = d[17];
}

void HostUSBClearDevice(HostUSBDevice *device)
{
	free(device->descriptors);
	memset(device, 0, sizeof(*device));
}

int HostUSBReadDevice(const char *sysname, HostUSBDevice *device)
{
	memset(device, 0, sizeof(*device));
	if (!is_device_name(sysname) || strlen(sysname) >= sizeof(device->sysname)) {
		errno = EINVAL;
		return -1;
	}
	snprintf(device->sysname, sizeof(device->sysname), "%s", sysname);

	long value;
	pick_roots();
	if (read_number(sysname, "busnum", 10, &value) < 0)
		goto fail;
	device->busnum = (int) value;
	if (read_number(sysname, "devnum", 10, &value) < 0)
		goto fail;
	device->devnum = (int) value;
	if (read_number(sysname, "bConfigurationValue", 10, &value) == 0)
		device->activeConfiguration = (int) value;

	char text[64];
	device->speed = read_attribute(sysname, "speed", text, sizeof(text)) > 0 ? parse_speed(text) : HostUSBSpeedFull;
	device->locationID = HostUSBLocationID(sysname, device->busnum);

	char path[1024];
	snprintf(path, sizeof(path), "%s/%s/descriptors", sysfs_root, sysname);
	if (read_descriptor_file(path, &device->descriptors, &device->descriptorsLength) < 0)
		goto fail;
	parse_device_descriptor(device);

	read_attribute(sysname, "manufacturer", device->manufacturer, sizeof(device->manufacturer));
	read_attribute(sysname, "product", device->product, sizeof(device->product));
	read_attribute(sysname, "serial", device->serial, sizeof(device->serial));
	return 0;

fail:
	{
		int saved = errno ? errno : ENODEV;
		HostUSBClearDevice(device);
		errno = saved;
		return -1;
	}
}

int HostUSBReadAddress(int busnum, int devnum, HostUSBDevice *device)
{
	memset(device, 0, sizeof(*device));
	pick_roots();
	DIR *dir = opendir(sysfs_root);
	if (!dir)
		return -1;

	struct dirent *entry;
	while ((entry = readdir(dir)) != NULL) {
		long value;
		if (!is_device_name(entry->d_name)
				|| read_number(entry->d_name, "busnum", 10, &value) < 0 || value != busnum
				|| read_number(entry->d_name, "devnum", 10, &value) < 0 || value != devnum)
			continue;
		int result = HostUSBReadDevice(entry->d_name, device);
		int saved = errno;
		closedir(dir);
		errno = saved;
		return result;
	}
	closedir(dir);
	errno = ENOENT;
	return -1;
}

int HostUSBReadNode(int busnum, int devnum, HostUSBDevice *device)
{
	char path[1024];
	memset(device, 0, sizeof(*device));
	pick_roots();
	snprintf(path, sizeof(path), "%s/%03d/%03d", usbfs_root, busnum, devnum);
	if (read_descriptor_file(path, &device->descriptors, &device->descriptorsLength) < 0)
		return -1;
	device->busnum = busnum;
	device->devnum = devnum;
	parse_device_descriptor(device);
	return 0;
}

int HostUSBPresent(int busnum, int devnum)
{
	char path[1024];
	pick_roots();
	snprintf(path, sizeof(path), "%s/%03d/%03d", usbfs_root, busnum, devnum);
	return access(path, F_OK) == 0;
}

static int compare_devices(const void *a, const void *b)
{
	const HostUSBDevice *x = a, *y = b;
	if (x->busnum != y->busnum)
		return x->busnum - y->busnum;
	return x->devnum - y->devnum;
}

int HostUSBListDevices(HostUSBDevice **devices)
{
	*devices = NULL;
	pick_roots();
	DIR *dir = opendir(sysfs_root);
	if (!dir)
		return -1;

	int count = 0, capacity = 0;
	HostUSBDevice *list = NULL;
	struct dirent *entry;
	while ((entry = readdir(dir)) != NULL) {
		if (!is_device_name(entry->d_name))
			continue;
		if (count == capacity) {
			int grown = capacity ? capacity * 2 : 16;
			HostUSBDevice *bigger = realloc(list, sizeof(*list) * grown);
			if (!bigger)
				break;
			list = bigger;
			capacity = grown;
		}
		/* A device that goes away while it is read is left out. */
		if (HostUSBReadDevice(entry->d_name, &list[count]) == 0)
			count++;
	}
	closedir(dir);

	if (count > 1)
		qsort(list, count, sizeof(*list), compare_devices);
	*devices = list;
	return count;
}

void HostUSBFreeDevices(HostUSBDevice *devices, int count)
{
	for (int i = 0; i < count; i++)
		free(devices[i].descriptors);
	free(devices);
}

const uint8_t *HostUSBConfiguration(const HostUSBDevice *device, int index, size_t *length)
{
	size_t offset = device->descriptors[0];
	if (offset < DEVICE_DESCRIPTOR_SIZE)
		offset = DEVICE_DESCRIPTOR_SIZE;

	for (int i = 0; offset + CONFIGURATION_DESCRIPTOR_SIZE <= device->descriptorsLength; i++) {
		const uint8_t *c = device->descriptors + offset;
		if (c[1] != DT_CONFIGURATION || c[0] < CONFIGURATION_DESCRIPTOR_SIZE)
			return NULL;
		size_t total = le16(c + 2);
		if (total < c[0])
			total = c[0];
		size_t available = device->descriptorsLength - offset;
		if (total > available)
			total = available;
		if (i == index) {
			*length = total;
			return c;
		}
		offset += total;
	}
	return NULL;
}

const uint8_t *HostUSBConfigurationByValue(const HostUSBDevice *device, int value, size_t *length)
{
	const uint8_t *c;
	for (int i = 0; (c = HostUSBConfiguration(device, i, length)) != NULL; i++) {
		if (c[5] == value)
			return c;
	}
	return NULL;
}

int HostUSBInterfaces(const uint8_t *configuration, size_t length, HostUSBInterface *interfaces, int max)
{
	int count = 0;
	HostUSBInterface *current = NULL;
	HostUSBEndpoint *ep = NULL;
	size_t offset = configuration[0];

	while (offset + 2 <= length) {
		const uint8_t *d = configuration + offset;
		uint8_t size = d[0];
		if (size < 2 || offset + size > length)
			break;

		if (d[1] == DT_INTERFACE && size >= 9) {
			ep = NULL;
			if (current)
				current->descriptorLength = (size_t) (d - current->descriptor);
			if (count++ >= max) {
				/* Counted only */
				current = NULL;
				offset += size;
				continue;
			}
			current = &interfaces[count - 1];
			memset(current, 0, sizeof(*current));
			current->bInterfaceNumber = d[2];
			current->bAlternateSetting = d[3];
			current->bInterfaceClass = d[5];
			current->bInterfaceSubClass = d[6];
			current->bInterfaceProtocol = d[7];
			current->iInterface = d[8];
			current->descriptor = d;
		} else if (d[1] == DT_ENDPOINT && size >= 7 && current
				&& current->bNumEndpoints < HOSTUSB_MAX_ENDPOINTS) {
			ep = &current->endpoints[current->bNumEndpoints++];
			ep->bEndpointAddress = d[2];
			ep->bmAttributes = d[3];
			ep->wMaxPacketSize = le16(d + 4);
			ep->bInterval = d[6];
		} else if (d[1] == DT_ENDPOINT_COMPANION && size >= 6 && ep) {
			ep->bMaxBurst = d[2] > 15 ? 15 : d[2]; /* 15 is the most there is */
			ep->companionAttributes = d[3];
			ep->wBytesPerInterval = le16(d + 4);
		}
		offset += size;
	}
	if (current)
		current->descriptorLength = (size_t) (configuration + offset - current->descriptor);
	return count;
}

HostUSBInterface *HostUSBCopyInterfaces(const uint8_t *configuration, size_t length, int *count)
{
	*count = 0;
	int total = HostUSBInterfaces(configuration, length, NULL, 0);
	if (total <= 0)
		return NULL;
	HostUSBInterface *interfaces = calloc((size_t) total, sizeof(*interfaces));
	if (!interfaces)
		return NULL;
	*count = HostUSBInterfaces(configuration, length, interfaces, total);
	return interfaces;
}

HostUSBInterface *HostUSBCopyFirstSettings(const uint8_t *configuration, size_t length, int *count)
{
	int total;
	HostUSBInterface *interfaces = HostUSBCopyInterfaces(configuration, length, &total);
	uint8_t seen[256] = { 0 };
	int kept = 0;
	for (int i = 0; i < total; i++) {
		if (interfaces[i].bAlternateSetting != 0 || seen[interfaces[i].bInterfaceNumber])
			continue;
		seen[interfaces[i].bInterfaceNumber] = 1;
		interfaces[kept++] = interfaces[i];
	}
	*count = kept;
	if (!kept) {
		free(interfaces);
		return NULL;
	}
	return interfaces;
}

void HostUSBEntryName(const char *product, char *name, size_t size)
{
	size_t length = strlen(product);
	if (length >= size) {
		length = size - 1;
		while (length > 0 && (product[length] & 0xc0) == 0x80)
			length--;
	}
	for (size_t i = 0; i < length; i++)
		name[i] = product[i] == '/' ? '_' : product[i];
	name[length] = '\0';
}

/* --- Requests ----------------------------------------------------------- */

static int checked(int r)
{
	return r < 0 ? -errno : r;
}

int HostUSBOpen(const HostUSBDevice *device)
{
	char path[1024];
	pick_roots();
	snprintf(path, sizeof(path), "%s/%03d/%03d", usbfs_root, device->busnum, device->devnum);
	return checked(open(path, O_RDWR | O_CLOEXEC));
}

int HostUSBClaimInterface(int fd, unsigned int interface)
{
	return checked(ioctl(fd, HOSTUSB_CLAIMINTERFACE, &interface));
}

int HostUSBReleaseInterface(int fd, unsigned int interface)
{
	return checked(ioctl(fd, HOSTUSB_RELEASEINTERFACE, &interface));
}

int HostUSBSetInterface(int fd, unsigned int interface, unsigned int alternate)
{
	struct hostusb_setinterface request = { interface, alternate };
	return checked(ioctl(fd, HOSTUSB_SETINTERFACE, &request));
}

int HostUSBSetConfiguration(int fd, int value)
{
	return checked(ioctl(fd, HOSTUSB_SETCONFIGURATION, &value));
}

int HostUSBClearHalt(int fd, uint8_t endpoint)
{
	unsigned int ep = endpoint;
	return checked(ioctl(fd, HOSTUSB_CLEAR_HALT, &ep));
}

int HostUSBResetEndpoint(int fd, uint8_t endpoint)
{
	unsigned int ep = endpoint;
	return checked(ioctl(fd, HOSTUSB_RESETEP, &ep));
}

int HostUSBReset(int fd)
{
	return checked(ioctl(fd, HOSTUSB_RESET, 0));
}

/* --- Asynchronous transfers ------------------------------------------- */

typedef struct {
	struct hostusb_urb urb; /* first, the kernel hands its address back */
	HostUSBAsync async;
} AsyncTransfer;

HostUSBAsync *HostUSBSubmit(int fd, int type, uint8_t endpoint, void *data, uint32_t length, void *context)
{
	unsigned char urbType;
	switch (type) {
	case HostUSBTransferControl:
		if (length < 8) {
			errno = EINVAL;
			return NULL;
		}
		urbType = HOSTUSB_URB_TYPE_CONTROL;
		break;
	case HostUSBTransferBulk:
		urbType = HOSTUSB_URB_TYPE_BULK;
		break;
	case HostUSBTransferInterrupt:
		urbType = HOSTUSB_URB_TYPE_INTERRUPT;
		break;
	default:
		errno = EINVAL;
		return NULL;
	}
	if (length > 0x7fffffff) {
		errno = EINVAL;
		return NULL;
	}

	AsyncTransfer *t = calloc(1, sizeof(*t));
	if (!t)
		return NULL;
	t->urb.type = urbType;
	t->urb.endpoint = endpoint;
	t->urb.buffer = data;
	t->urb.buffer_length = (int) length;
	t->urb.usercontext = t;
	t->async.opaque = t;
	t->async.context = context;

	if (ioctl(fd, HOSTUSB_SUBMITURB, &t->urb) < 0) {
		int saved = errno;
		free(t);
		errno = saved;
		return NULL;
	}
	return &t->async;
}

int HostUSBDiscard(int fd, HostUSBAsync *transfer)
{
	AsyncTransfer *t = transfer->opaque;
	return checked(ioctl(fd, HOSTUSB_DISCARDURB, &t->urb));
}

/*
 * The kernel writes a URB's status into the URB itself, as a Linux errno
 * value (Documentation/driver-api/usb/error-codes.rst), so it does not go
 * through the errno translation that the result of a system call does.
 */
static int urb_status(int status)
{
	switch (status) {
	case 0:
		return 0;
	case -2:	/* ENOENT: unlinked synchronously (discarded) */
		return -ENOENT;
	case -104:	/* ECONNRESET: unlinked asynchronously */
		return -ECONNRESET;
	case -19:	/* ENODEV: the device is gone */
		return -ENODEV;
	case -108:	/* ESHUTDOWN: the host controller is gone */
		return -ESHUTDOWN;
	case -32:	/* EPIPE: endpoint stalled */
		return -EPIPE;
	case -110:	/* ETIMEDOUT */
		return -ETIMEDOUT;
	case -75:	/* EOVERFLOW: the device sent more than asked for */
		return -EOVERFLOW;
	case -71:	/* EPROTO */
	case -84:	/* EILSEQ */
	case -62:	/* ETIME */
		return -EPROTO;
	default:
		return -EIO;
	}
}

HostUSBAsync *HostUSBReap(int fd)
{
	struct hostusb_urb *urb = NULL;
	if (ioctl(fd, HOSTUSB_REAPURBNDELAY, &urb) < 0)
		return NULL;
	AsyncTransfer *t = urb->usercontext;
	t->async.status = urb_status(urb->status);
	t->async.actualLength = urb->actual_length < 0 ? 0 : (uint32_t) urb->actual_length;
	return &t->async;
}

void HostUSBFreeAsync(HostUSBAsync *transfer)
{
	if (transfer)
		free(transfer->opaque);
}
