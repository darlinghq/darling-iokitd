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

#include "HostGPU.h"
#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// The first line of a file, or 0 if there is none
static int read_line(const char* directory, const char* file, char* line, size_t size)
{
	char path[PATH_MAX];
	snprintf(path, sizeof(path), "%s/%s", directory, file);

	FILE* f = fopen(path, "r");
	if (!f)
		return 0;

	int ok = fgets(line, (int) size, f) != NULL;
	fclose(f);
	if (ok)
		line[strcspn(line, "\r\n")] = '\0';
	return ok && line[0] != '\0';
}

static int read_number(const char* directory, const char* file, int base, uint64_t* value)
{
	char line[64];
	if (!read_line(directory, file, line, sizeof(line)))
		return 0;
	*value = strtoull(line, NULL, base);
	return 1;
}

static uint32_t read_hex(const char* directory, const char* file)
{
	uint64_t value = 0;
	read_number(directory, file, 16, &value);
	return (uint32_t) value;
}

// Domain, bus, device and function of the PCI device, from its "uevent" (PCI_SLOT_NAME=domain:bus:device.function)
static void read_slot(const char* directory, struct host_gpu* gpu)
{
	char path[PATH_MAX], line[128];
	snprintf(path, sizeof(path), "%s/uevent", directory);

	FILE* f = fopen(path, "r");
	if (!f)
		return;
	while (fgets(line, sizeof(line), f))
	{
		unsigned domain, bus, device, function;
		if (sscanf(line, "PCI_SLOT_NAME=%x:%x:%x.%x", &domain, &bus, &device, &function) == 4)
		{
			gpu->domain = domain;
			gpu->bus = bus;
			gpu->device = device;
			gpu->function = function;
			break;
		}
	}
	fclose(f);
}

static void read_driver(const char* directory, char* driver, size_t size)
{
	char path[PATH_MAX], target[PATH_MAX];
	snprintf(path, sizeof(path), "%s/driver", directory);

	ssize_t length = readlink(path, target, sizeof(target) - 1);
	if (length <= 0)
		return;
	target[length] = '\0';

	const char* name = strrchr(target, '/');
	snprintf(driver, size, "%s", name ? name + 1 : target);
}

static void read_card(const char* sysfs_drm_directory, const char* card, struct host_gpu* gpu)
{
	char device[PATH_MAX], pci[PATH_MAX + 4];
	uint64_t value;

	memset(gpu, 0, sizeof(*gpu));
	snprintf(gpu->card, sizeof(gpu->card), "%s", card);
	snprintf(device, sizeof(device), "%s/%s/device", sysfs_drm_directory, card);

	read_driver(device, gpu->driver, sizeof(gpu->driver));
	if (read_number(device, "mem_info_vram_total", 10, &value))
		gpu->vram_bytes = value;

	// The card's device is the PCI device itself, except for a paravirtual GPU, whose card belongs
	// to a virtio device that sits on the PCI device.
	snprintf(pci, sizeof(pci), "%s", device);
	if (!read_number(pci, "class", 16, &value))
	{
		snprintf(pci, sizeof(pci), "%s/..", device);
		if (!read_number(pci, "class", 16, &value))
			snprintf(pci, sizeof(pci), "%s", device);
	}

	char line[64];
	if (read_line(pci, "vendor", line, sizeof(line)) && read_line(pci, "device", line, sizeof(line)))
	{
		gpu->has_ids = 1;
		gpu->vendor_id = read_hex(pci, "vendor");
		gpu->device_id = read_hex(pci, "device");
	}

	// 0x03: the PCI display class
	if (gpu->has_ids && read_number(pci, "class", 16, &value) && (value >> 16) == 0x03)
	{
		gpu->is_pci = 1;
		gpu->class_code = (uint32_t) value;
		gpu->subsystem_vendor_id = read_hex(pci, "subsystem_vendor");
		gpu->subsystem_id = read_hex(pci, "subsystem_device");
		gpu->revision_id = read_hex(pci, "revision");
		gpu->boot_vga = read_number(pci, "boot_vga", 10, &value) && value == 1;
		read_slot(pci, gpu);
	}
}

// "cardN" and nothing else: the connectors of a device are "cardN-<connector>" in the same directory
static int is_card_name(const char* name)
{
	if (strncmp(name, "card", 4) != 0 || name[4] == '\0' || strlen(name) >= 32)
		return 0;
	for (const char* c = name + 4; *c; c++)
	{
		if (!isdigit((unsigned char) *c))
			return 0;
	}
	return 1;
}

static int compare_gpus(const void* a, const void* b)
{
	const struct host_gpu* first = a;
	const struct host_gpu* second = b;

	if (first->boot_vga != second->boot_vga)
		return second->boot_vga - first->boot_vga;
	return atoi(first->card + 4) - atoi(second->card + 4);
}

size_t host_gpus(const char* sysfs_drm_directory, struct host_gpu* gpus, size_t max)
{
	DIR* directory = opendir(sysfs_drm_directory);
	if (!directory)
		return 0;

	size_t count = 0;
	struct dirent* entry;
	while (count < max && (entry = readdir(directory)) != NULL)
	{
		if (is_card_name(entry->d_name))
			read_card(sysfs_drm_directory, entry->d_name, &gpus[count++]);
	}
	closedir(directory);

	qsort(gpus, count, sizeof(*gpus), compare_gpus);
	return count;
}

// Looks up the vendor and device names in a pci.ids file: "vvvv  name" lines, followed by
// "<tab>dddd  name" lines of that vendor's devices.
static void lookup_pci_ids(const char* path, uint32_t vendor, uint32_t device,
	char* vendor_name, size_t vendor_size, char* device_name, size_t device_size)
{
	FILE* f = path ? fopen(path, "r") : NULL;
	if (!f)
		return;

	char line[512];
	int in_vendor = 0;
	while (fgets(line, sizeof(line), f))
	{
		line[strcspn(line, "\r\n")] = '\0';
		if (isxdigit((unsigned char) line[0]) && isxdigit((unsigned char) line[1]) &&
			isxdigit((unsigned char) line[2]) && isxdigit((unsigned char) line[3]) && line[4] == ' ')
		{
			if (in_vendor)
				break;
			if (strtoul(line, NULL, 16) == vendor)
			{
				in_vendor = 1;
				snprintf(vendor_name, vendor_size, "%s", line + 4 + strspn(line + 4, " "));
			}
		}
		else if (in_vendor && line[0] == '\t' && isxdigit((unsigned char) line[1]))
		{
			char* end;
			if (strtoul(line + 1, &end, 16) == device && *end == ' ')
			{
				snprintf(device_name, device_size, "%s", end + strspn(end, " "));
				break;
			}
		}
	}
	fclose(f);
}

int host_gpu_name(const struct host_gpu* gpu, const char* pci_ids_path, char* name, size_t size)
{
	char vendor_name[128] = "", device_name[256] = "";

	if (gpu->has_ids)
		lookup_pci_ids(pci_ids_path, gpu->vendor_id, gpu->device_id,
			vendor_name, sizeof(vendor_name), device_name, sizeof(device_name));

	// the names GPUs of these vendors go by on macOS; pci.ids has the full company names
	const char* vendor = vendor_name;
	if (gpu->has_ids && gpu->vendor_id == 0x10de)
		vendor = "NVIDIA";
	else if (gpu->has_ids && gpu->vendor_id == 0x1002)
		vendor = "AMD";
	else if (gpu->has_ids && gpu->vendor_id == 0x8086)
		vendor = "Intel";

	// pci.ids writes "chip [product]": the product is the name people know
	char* product = device_name;
	char* open = strchr(device_name, '[');
	char* close = open ? strrchr(open, ']') : NULL;
	if (close)
	{
		*close = '\0';
		product = open + 1;
	}

	if (product[0] != '\0')
		snprintf(name, size, "%s%s%s", vendor, vendor[0] ? " " : "", product);
	else if (vendor[0] != '\0')
		snprintf(name, size, "%s GPU", vendor);
	else if (gpu->driver[0] != '\0')
		snprintf(name, size, "%s GPU", gpu->driver);
	else
		return 0;
	return 1;
}
