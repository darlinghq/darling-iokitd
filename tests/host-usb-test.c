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
 * Test driver for HostUSB.c, built natively on Linux by tests/host-usb.py.
 * It includes HostUSB.c itself, to compare the usbfs ABI spelled out there
 * with the kernel's header.
 *
 *   host-usb-test abi
 *       compares the ioctl numbers and structure layouts with
 *       linux/usbdevice_fs.h;
 *   host-usb-test tree <sysfs root> <usbfs root>
 *       lists the made-up tree that host-usb.py writes and checks it;
 *   host-usb-test list [<sysfs root>]
 *       prints one line per device of the host (or the given tree):
 *       "dev <sysname> <vid>:<pid> loc <id> speed <n> cfg <n> settings <n>".
 */
#include "../src/HostUSB.c"

#include <linux/usbdevice_fs.h>
#include <stddef.h>

static int failures;

#define CHECK(cond, ...) do { \
	if (!(cond)) { \
		failures++; \
		printf("FAIL %s:%d: ", __FILE__, __LINE__); \
		printf(__VA_ARGS__); \
		printf("\n"); \
	} \
} while (0)

static int test_abi(void)
{
	CHECK(HOSTUSB_SETINTERFACE == USBDEVFS_SETINTERFACE, "SETINTERFACE");
	CHECK(HOSTUSB_SETCONFIGURATION == USBDEVFS_SETCONFIGURATION, "SETCONFIGURATION");
	CHECK(HOSTUSB_SUBMITURB == USBDEVFS_SUBMITURB, "SUBMITURB");
	CHECK(HOSTUSB_DISCARDURB == USBDEVFS_DISCARDURB, "DISCARDURB");
	CHECK(HOSTUSB_REAPURBNDELAY == USBDEVFS_REAPURBNDELAY, "REAPURBNDELAY");
	CHECK(HOSTUSB_CLAIMINTERFACE == USBDEVFS_CLAIMINTERFACE, "CLAIMINTERFACE");
	CHECK(HOSTUSB_RELEASEINTERFACE == USBDEVFS_RELEASEINTERFACE, "RELEASEINTERFACE");
	CHECK(HOSTUSB_RESET == USBDEVFS_RESET, "RESET");
	CHECK(HOSTUSB_CLEAR_HALT == USBDEVFS_CLEAR_HALT, "CLEAR_HALT");
	CHECK(HOSTUSB_RESETEP == USBDEVFS_RESETEP, "RESETEP");
	CHECK(HOSTUSB_URB_TYPE_INTERRUPT == USBDEVFS_URB_TYPE_INTERRUPT, "URB_TYPE_INTERRUPT");
	CHECK(HOSTUSB_URB_TYPE_CONTROL == USBDEVFS_URB_TYPE_CONTROL, "URB_TYPE_CONTROL");
	CHECK(HOSTUSB_URB_TYPE_BULK == USBDEVFS_URB_TYPE_BULK, "URB_TYPE_BULK");

#define SAME(ours, theirs, field) \
	CHECK(offsetof(struct ours, field) == offsetof(struct theirs, field), #theirs "." #field)
	CHECK(sizeof(struct hostusb_urb) == sizeof(struct usbdevfs_urb), "urb size");
	SAME(hostusb_urb, usbdevfs_urb, status);
	SAME(hostusb_urb, usbdevfs_urb, flags);
	SAME(hostusb_urb, usbdevfs_urb, buffer);
	SAME(hostusb_urb, usbdevfs_urb, buffer_length);
	SAME(hostusb_urb, usbdevfs_urb, actual_length);
	SAME(hostusb_urb, usbdevfs_urb, error_count);
	SAME(hostusb_urb, usbdevfs_urb, signr);
	SAME(hostusb_urb, usbdevfs_urb, usercontext);

	/* URB statuses are Linux errno values; here, on Linux, they map to themselves */
	static const int statuses[] = { ENOENT, ECONNRESET, ENODEV, ESHUTDOWN, EPIPE, ETIMEDOUT, EOVERFLOW, EPROTO };
	for (size_t i = 0; i < sizeof(statuses) / sizeof(statuses[0]); i++)
		CHECK(urb_status(-statuses[i]) == -statuses[i], "urb status %d", statuses[i]);
	CHECK(urb_status(0) == 0, "urb status 0");
	CHECK(urb_status(-EILSEQ) == -EPROTO, "urb status EILSEQ");
	CHECK(urb_status(-ETIME) == -EPROTO, "urb status ETIME");
	CHECK(urb_status(-EREMOTEIO) == -EIO, "urb status EREMOTEIO");

	if (failures == 0)
		printf("abi: ok\n");
	return failures != 0;
}

static const HostUSBDevice *find(const HostUSBDevice *list, int count, const char *sysname)
{
	for (int i = 0; i < count; i++) {
		if (strcmp(list[i].sysname, sysname) == 0)
			return &list[i];
	}
	return NULL;
}

static int test_tree(const char *sysfs, const char *usbfs)
{
	HostUSBSetRoots(sysfs, usbfs);

	/* Names */
	CHECK(is_device_name("1-2"), "1-2");
	CHECK(is_device_name("3-1.2.3"), "3-1.2.3");
	CHECK(!is_device_name("usb1"), "usb1");
	CHECK(!is_device_name("1-2:1.0"), "1-2:1.0");
	CHECK(!is_device_name("1-"), "1-");
	CHECK(!is_device_name("1-2."), "1-2.");

	/* Location IDs */
	CHECK(HostUSBLocationID("2-1.4", 2) == 0x02140000, "2-1.4 %08x", HostUSBLocationID("2-1.4", 2));
	CHECK(HostUSBLocationID("1-2", 1) == 0x01200000, "1-2");
	CHECK(HostUSBLocationID("3-1.2.3", 3) == 0x03123000, "3-1.2.3");
	CHECK(HostUSBLocationID("1-1.2.3.4.5.6.7", 1) == 0x01123456, "deep path");
	CHECK(HostUSBLocationID("1-16", 1) == 0x01000000, "port above 15");

	/* Speeds */
	CHECK(parse_speed("1.5") == HostUSBSpeedLow, "1.5");
	CHECK(parse_speed("12") == HostUSBSpeedFull, "12");
	CHECK(parse_speed("480") == HostUSBSpeedHigh, "480");
	CHECK(parse_speed("5000") == HostUSBSpeedSuper, "5000");
	CHECK(parse_speed("10000") == HostUSBSpeedSuperPlus, "10000");
	CHECK(parse_speed("20000") == HostUSBSpeedSuperPlusBy2, "20000");

	HostUSBDevice *list;
	int count = HostUSBListDevices(&list);
	/* usb1 (root hub), 1-2:1.0 (interface) and 4-1 (no descriptors) are left out */
	CHECK(count == 4, "count %d", count);
	if (count >= 4) {
		CHECK(strcmp(list[0].sysname, "1-2") == 0 && strcmp(list[1].sysname, "2-1.4") == 0
				&& strcmp(list[2].sysname, "3-1") == 0 && strcmp(list[3].sysname, "3-2") == 0, "order %s %s %s %s",
				list[0].sysname, list[1].sysname, list[2].sysname, list[3].sysname);
	}

	const HostUSBDevice *d = find(list, count, "1-2");
	CHECK(d != NULL, "1-2 listed");
	if (d) {
		CHECK(d->busnum == 1 && d->devnum == 5, "bus/dev %d %d", d->busnum, d->devnum);
		CHECK(d->idVendor == 0x1209 && d->idProduct == 0x0001, "ids %04x %04x", d->idVendor, d->idProduct);
		CHECK(d->bcdUSB == 0x0200 && d->bcdDevice == 0x0123, "bcd %04x %04x", d->bcdUSB, d->bcdDevice);
		CHECK(d->bMaxPacketSize0 == 64 && d->bNumConfigurations == 1, "ep0/configs");
		CHECK(d->iManufacturer == 1 && d->iProduct == 2 && d->iSerialNumber == 3, "string indexes");
		CHECK(strcmp(d->manufacturer, "Example Maker") == 0, "manufacturer '%s'", d->manufacturer);
		CHECK(strcmp(d->product, "Example Audio") == 0, "product '%s'", d->product);
		CHECK(strcmp(d->serial, "") == 0, "serial '%s'", d->serial);
		CHECK(d->speed == HostUSBSpeedHigh, "speed %d", d->speed);
		CHECK(d->activeConfiguration == 1, "config %d", d->activeConfiguration);
		CHECK(d->locationID == 0x01200000, "location %08x", d->locationID);

		size_t len;
		const uint8_t *c = HostUSBConfiguration(d, 0, &len);
		CHECK(c != NULL && len == 9 + 9 + 9 + 7 + 7 + 9 + 9 + 9 + 7, "config 0 length %zu", len);
		CHECK(HostUSBConfiguration(d, 1, &len) == NULL, "no config 1");
		CHECK(HostUSBConfigurationByValue(d, 1, &len) == c, "config by value");
		CHECK(HostUSBConfigurationByValue(d, 2, &len) == NULL, "no config value 2");

		if (c) {
			HostUSBInterface ifs[8];
			HostUSBConfigurationByValue(d, 1, &len);
			int n = HostUSBInterfaces(c, len, ifs, 8);
			CHECK(n == 4, "interfaces %d", n);
			if (n == 4) {
				CHECK(ifs[0].bInterfaceNumber == 0 && ifs[0].bAlternateSetting == 0 && ifs[0].bNumEndpoints == 0,
						"if0 alt0");
				CHECK(ifs[1].bInterfaceNumber == 0 && ifs[1].bAlternateSetting == 1 && ifs[1].bNumEndpoints == 2,
						"if0 alt1");
				CHECK(ifs[1].endpoints[0].bEndpointAddress == 0x81 && ifs[1].endpoints[0].bmAttributes == 2
						&& ifs[1].endpoints[0].wMaxPacketSize == 512, "if0 alt1 ep0");
				CHECK(ifs[1].endpoints[1].bEndpointAddress == 0x02, "if0 alt1 ep1");
				CHECK(ifs[2].bInterfaceNumber == 1 && ifs[2].bInterfaceClass == 3, "if1 HID");
				CHECK(ifs[2].descriptorLength == 18, "if1 includes its class descriptor (%zu)", ifs[2].descriptorLength);
				CHECK(ifs[3].bInterfaceNumber == 2 && ifs[3].bNumEndpoints == 1
						&& ifs[3].endpoints[0].bmAttributes == 3 && ifs[3].endpoints[0].bInterval == 4, "if2 interrupt");
			}
			/* A short array only takes what fits, but all are counted */
			HostUSBInterface few[2];
			memset(few, 0xee, sizeof(few));
			CHECK(HostUSBInterfaces(c, len, few, 2) == 4, "all counted");
			CHECK(few[1].bInterfaceNumber == ifs[1].bInterfaceNumber
					&& few[1].descriptorLength == ifs[1].descriptorLength, "max respected");
			CHECK(HostUSBInterfaces(c, len, NULL, 0) == 4, "counted alone");
			int copied;
			HostUSBInterface *copy = HostUSBCopyInterfaces(c, len, &copied);
			CHECK(copy && copied == 4 && copy[3].endpoints[0].bInterval == 4, "copied");
			free(copy);
		}

		/* The made-up node is a plain file: it opens, and usbfs requests on it
		 * fail with the error the kernel gives, not a crash. */
		int fd = HostUSBOpen(d);
		CHECK(fd >= 0, "open %d", fd);
		if (fd >= 0) {
			uint8_t buf[18];
			CHECK(HostUSBSubmit(fd, HostUSBTransferBulk, 0x81, buf, sizeof(buf), NULL) == NULL && errno == ENOTTY,
					"submit fails");
			CHECK(HostUSBSubmit(fd, HostUSBTransferControl, 0, buf, 4, NULL) == NULL && errno == EINVAL,
					"control shorter than its setup packet");
			CHECK(HostUSBReap(fd) == NULL, "reap fails");
			close(fd);
		}
	}

	d = find(list, count, "2-1.4");
	CHECK(d != NULL, "2-1.4 listed");
	if (d) {
		CHECK(d->locationID == 0x02140000, "2-1.4 location");
		CHECK(d->speed == HostUSBSpeedFull, "2-1.4 speed");
		CHECK(d->activeConfiguration == 0, "2-1.4 unconfigured");
		CHECK(HostUSBOpen(d) == -ENOENT, "missing node gives -ENOENT");
	}

	d = find(list, count, "3-1");
	if (d) {
		size_t len;
		/* wTotalLength larger than the file is clamped */
		const uint8_t *c = HostUSBConfiguration(d, 0, &len);
		CHECK(c != NULL && len == 9 + 9, "clamped config %zu", len);
		CHECK(c != NULL && le16(c + 2) == len, "wTotalLength says so too (%u)", c ? le16(c + 2) : 0);
	}

	/* A wrong wTotalLength does not hide the configurations after it */
	d = find(list, count, "3-2");
	CHECK(d != NULL, "3-2 listed");
	if (d) {
		size_t len;
		const uint8_t *c = HostUSBConfiguration(d, 0, &len);
		CHECK(c != NULL && len == 9 + 9 && le16(c + 2) == len, "config 0 ends at config 1 (%zu)", len);
		c = HostUSBConfigurationByValue(d, 2, &len);
		CHECK(c != NULL && len == 9 + 9 + 7 + 6 + 7 + 6 + 7, "config 1 (%zu)", c ? len : 0);
		HostUSBInterface i;
		if (c && HostUSBInterfaces(c, len, &i, 1) == 1) {
			CHECK(i.bNumEndpoints == 3 && i.endpoints[0].bMaxBurst == 15 && i.endpoints[0].companionAttributes == 4,
					"bulk companion");
			CHECK(i.endpoints[1].bMaxBurst == 1 && i.endpoints[1].companionAttributes == 2
					&& i.endpoints[1].wBytesPerInterval == 6144, "isochronous companion");
			CHECK(i.endpoints[2].bMaxBurst == 0 && i.endpoints[2].wBytesPerInterval == 0, "no companion");
		}
		/* 126 characters of three bytes each, not cut inside one */
		CHECK(strlen(d->product) == 378, "long string (%zu)", strlen(d->product));
	}

	CHECK(HostUSBPresent(1, 5) && !HostUSBPresent(1, 6), "present");

	/* One entry per interface number, the first setting, however often it is described */
	static const uint8_t twice[] = {
		9, 2, 45, 0, 2, 1, 0, 0x80, 50,
		9, 4, 0, 0, 0, 0xff, 1, 0, 0,
		9, 4, 0, 1, 0, 0xff, 2, 0, 0,
		9, 4, 0, 0, 0, 0xff, 3, 0, 0,
		9, 4, 1, 0, 0, 0xff, 4, 0, 0,
	};
	int settings;
	HostUSBInterface *first = HostUSBCopyFirstSettings(twice, sizeof(twice), &settings);
	CHECK(settings == 2 && first && first[0].bInterfaceSubClass == 1 && first[1].bInterfaceNumber == 1,
			"first settings %d", settings);
	free(first);

	char entry[8];
	HostUSBEntryName("a/b", entry, sizeof(entry));
	CHECK(strcmp(entry, "a_b") == 0, "entry name '%s'", entry);
	HostUSBEntryName("abcde\xe4\xb8\x80z", entry, sizeof(entry));
	CHECK(strcmp(entry, "abcde") == 0, "entry name cut inside a character '%s'", entry);
	HostUSBEntryName("abcdefghij", entry, sizeof(entry));
	CHECK(strcmp(entry, "abcdefg") == 0, "long entry name '%s'", entry);

	HostUSBDevice node;
	CHECK(HostUSBReadAddress(1, 5, &node) == 0 && strcmp(node.sysname, "1-2") == 0 && node.idVendor == 0x1209,
			"descriptors from sysfs by address");
	HostUSBClearDevice(&node);
	CHECK(HostUSBReadAddress(1, 6, &node) < 0 && errno == ENOENT, "no device at that address");
	CHECK(HostUSBReadNode(1, 5, &node) == 0, "descriptors from the usbfs node");
	if (node.descriptors) {
		size_t len;
		CHECK(node.idVendor == 0x1209 && node.idProduct == 0x0001 && node.busnum == 1 && node.devnum == 5,
				"node ids");
		CHECK(HostUSBConfigurationByValue(&node, 1, &len) != NULL && len == 75, "node configuration");
		HostUSBClearDevice(&node);
	}
	/* A usbfs node has a gap where a configuration is shorter than it claims */
	CHECK(HostUSBReadNode(1, 7, &node) == 0, "node with a gap");
	if (node.descriptors) {
		size_t len;
		const uint8_t *c = HostUSBConfiguration(&node, 0, &len);
		CHECK(c != NULL && len == 9 + 9 && le16(c + 2) == len, "gap closed (%zu)", len);
		CHECK(HostUSBConfigurationByValue(&node, 2, &len) != NULL && len == 9 + 9 + 7, "configuration after the gap");
		HostUSBClearDevice(&node);
	}
	CHECK(HostUSBReadNode(1, 6, &node) < 0 && errno == ENOENT, "missing node");

	HostUSBDevice one;
	CHECK(HostUSBReadDevice("../../etc", &one) < 0 && errno == EINVAL, "bad name refused");
	CHECK(HostUSBReadDevice("9-9", &one) < 0, "missing device");

	HostUSBFreeDevices(list, count);
	if (failures == 0)
		printf("tree: ok\n");
	return failures != 0;
}

static int list_devices(const char *sysfs)
{
	if (sysfs)
		HostUSBSetRoots(sysfs, NULL);
	HostUSBDevice *list;
	int count = HostUSBListDevices(&list);
	if (count < 0) {
		printf("none (%s)\n", strerror(errno));
		return 0;
	}
	for (int i = 0; i < count; i++) {
		size_t len;
		int interfaces = 0;
		const uint8_t *c = HostUSBConfigurationByValue(&list[i], list[i].activeConfiguration, &len);
		if (c)
			interfaces = HostUSBInterfaces(c, len, NULL, 0);
		printf("dev %s %04x:%04x loc %08x speed %d cfg %d settings %d\n", list[i].sysname, list[i].idVendor,
				list[i].idProduct, list[i].locationID, list[i].speed, list[i].activeConfiguration, interfaces);
	}
	HostUSBFreeDevices(list, count);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc >= 2 && strcmp(argv[1], "abi") == 0)
		return test_abi();
	if (argc >= 4 && strcmp(argv[1], "tree") == 0)
		return test_tree(argv[2], argv[3]);
	if (argc >= 2 && strcmp(argv[1], "list") == 0)
		return list_devices(argc >= 3 ? argv[2] : NULL);
	fprintf(stderr, "usage: host-usb-test abi | tree <sysfs> <usbfs> | list [<sysfs>]\n");
	return 2;
}
