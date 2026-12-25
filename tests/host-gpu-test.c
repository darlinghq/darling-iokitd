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

// Host test of HostGPU.c, run by host-gpu.py with an empty directory to build a fake sysfs in.

#include "../src/HostNVML.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

static char root[2048];

static void make_dir(const char* path)
{
	char full[4096];
	snprintf(full, sizeof(full), "%s/%s", root, path);
	for (char* c = full + strlen(root) + 1; *c; c++)
	{
		if (*c == '/')
		{
			*c = '\0';
			mkdir(full, 0700);
			*c = '/';
		}
	}
	mkdir(full, 0700);
}

static void put(const char* directory, const char* file, const char* text)
{
	char path[4096];
	make_dir(directory);
	snprintf(path, sizeof(path), "%s/%s/%s", root, directory, file);
	FILE* f = fopen(path, "w");
	if (!f)
		exit(2);
	fputs(text, f);
	fclose(f);
}

static void link_to(const char* target, const char* path)
{
	char full[4096];
	snprintf(full, sizeof(full), "%s/%s", root, path);
	if (symlink(target, full) != 0)
		exit(2);
}

static void pci_device(const char* directory, const char* vendor, const char* device, const char* class_code,
	const char* boot_vga, const char* slot)
{
	char uevent[128];
	put(directory, "vendor", vendor);
	put(directory, "device", device);
	put(directory, "class", class_code);
	put(directory, "subsystem_vendor", "0x1043\n");
	put(directory, "subsystem_device", "0x8868\n");
	put(directory, "revision", "0xa1\n");
	if (boot_vga)
		put(directory, "boot_vga", boot_vga);
	snprintf(uevent, sizeof(uevent), "DRIVER=x\nPCI_SLOT_NAME=%s\n", slot);
	put(directory, "uevent", uevent);
}

// A fake NVML: one GPU at 00000000:0a:00.1 with 12 GiB
static int nvml_present, nvml_init_result, nvml_missing_symbol, nvml_initialized;

static int fake_init(void) { if (nvml_init_result == 0) nvml_initialized++; return nvml_init_result; }
static int fake_shutdown(void) { nvml_initialized--; return 0; }

static int fake_by_bus_id(const char* bus_id, void** device)
{
	if (strcmp(bus_id, "00000000:0a:00.1") != 0)
		return 6; // NVML_ERROR_NOT_FOUND
	*device = &nvml_present;
	return 0;
}

static int fake_memory_info(void* device, unsigned long long memory[3])
{
	(void) device;
	memory[0] = 12ULL << 30;
	memory[1] = 11ULL << 30;
	memory[2] = 1ULL << 30;
	return 0;
}

static void* fake_open(const char* name)
{
	return nvml_present && strcmp(name, "libnvidia-ml.so.1") == 0 ? &nvml_present : NULL;
}

static void* fake_find(void* library, const char* symbol)
{
	(void) library;
	if (nvml_missing_symbol && strcmp(symbol, "nvmlDeviceGetMemoryInfo") == 0)
		return NULL;
	if (strcmp(symbol, "nvmlInit_v2") == 0)
		return (void*) fake_init;
	if (strcmp(symbol, "nvmlShutdown") == 0)
		return (void*) fake_shutdown;
	if (strcmp(symbol, "nvmlDeviceGetHandleByPciBusId_v2") == 0)
		return (void*) fake_by_bus_id;
	if (strcmp(symbol, "nvmlDeviceGetMemoryInfo") == 0)
		return (void*) fake_memory_info;
	return NULL;
}

static void test_nvml(void)
{
	struct host_gpu gpu;
	memset(&gpu, 0, sizeof(gpu));
	gpu.bus = 0x0a;
	gpu.function = 1;

	CHECK(host_nvml_vram(fake_open, fake_find, &gpu) == 0);
	nvml_present = 1;
	CHECK(host_nvml_vram(fake_open, fake_find, &gpu) == 12ULL << 30);
	nvml_missing_symbol = 1;
	CHECK(host_nvml_vram(fake_open, fake_find, &gpu) == 0);
	nvml_missing_symbol = 0;
	nvml_init_result = 9; // NVML_ERROR_DRIVER_NOT_LOADED
	CHECK(host_nvml_vram(fake_open, fake_find, &gpu) == 0);
	nvml_init_result = 0;
	gpu.domain = 1; // another device
	CHECK(host_nvml_vram(fake_open, fake_find, &gpu) == 0);
	CHECK(nvml_initialized == 0);
}

int main(int argc, char** argv)
{
	test_nvml();
	if (argc != 2)
		return 2;
	snprintf(root, sizeof(root), "%s", argv[1]);

	// a discrete card that is not the boot device, and the boot device
	pci_device("card0/device", "0x1002\n", "0x73bf\n", "0x038000\n", "0\n", "0000:03:00.0");
	put("card0/device", "mem_info_vram_total", "17163091968\n");
	link_to("../../../bus/pci/drivers/amdgpu", "card0/device/driver");
	pci_device("card1/device", "0x10de\n", "0x2487\n", "0x030000\n", "1\n", "0000:0a:00.1");
	// connectors are not cards
	make_dir("card1-DP-1");
	// a paravirtual GPU: the card's device is a virtio device on the PCI device
	pci_device("pci2", "0x1af4\n", "0x1050\n", "0x030000\n", NULL, "0000:00:02.0");
	put("pci2/virtio0", "vendor", "0x1af4\n");
	put("pci2/virtio0", "device", "0x0010\n");
	make_dir("card2");
	link_to("../pci2/virtio0", "card2/device");
	// a platform device: no PCI ids
	make_dir("card3/device");
	// not a display device (a processing accelerator)
	pci_device("card10/device", "0x8086\n", "0x1234\n", "0x120000\n", NULL, "0000:00:05.0");

	struct host_gpu gpus[8];
	size_t count = host_gpus(root, gpus, 8);
	CHECK(count == 5);
	CHECK(!strcmp(gpus[0].card, "card1"));
	CHECK(!strcmp(gpus[1].card, "card0"));
	CHECK(!strcmp(gpus[2].card, "card2"));
	CHECK(!strcmp(gpus[3].card, "card3"));
	CHECK(!strcmp(gpus[4].card, "card10"));

	CHECK(gpus[0].is_pci && gpus[0].boot_vga);
	CHECK(gpus[0].vendor_id == 0x10de && gpus[0].device_id == 0x2487 && gpus[0].class_code == 0x030000);
	CHECK(gpus[0].subsystem_vendor_id == 0x1043 && gpus[0].subsystem_id == 0x8868 && gpus[0].revision_id == 0xa1);
	CHECK(gpus[0].domain == 0 && gpus[0].bus == 10 && gpus[0].device == 0 && gpus[0].function == 1);
	CHECK(gpus[1].is_pci && gpus[1].class_code == 0x038000 && gpus[1].vram_bytes == 17163091968ull);
	CHECK(!strcmp(gpus[1].driver, "amdgpu"));
	CHECK(gpus[2].is_pci && gpus[2].vendor_id == 0x1af4 && gpus[2].device_id == 0x1050 && gpus[2].device == 2);
	CHECK(!gpus[3].is_pci && !gpus[3].has_ids);
	CHECK(!gpus[4].is_pci && gpus[4].has_ids && gpus[4].vendor_id == 0x8086);
	CHECK(host_gpus(root, gpus, 2) == 2);
	CHECK(host_gpus("/nonexistent", gpus, 8) == 0);

	put(".", "pci.ids",
		"# comment\n"
		"1002  Advanced Micro Devices, Inc. [AMD/ATI]\n"
		"\t73bf  Navi 21 [Radeon RX 6800/6800 XT / 6900 XT]\n"
		"\t\t1002 0e3a  Radeon RX 6900 XT\n"
		"10de  NVIDIA Corporation\n"
		"\t2486  GA104 [Other]\n"
		"\t2487  GA104 [GeForce RTX 3060]\n"
		"1af4  Red Hat, Inc.\n"
		"\t1050  Virtio 1.0 GPU\n"
		"C 03  Display controller\n");
	char ids[4096], name[320];
	snprintf(ids, sizeof(ids), "%s/pci.ids", root);

	count = host_gpus(root, gpus, 8);
	CHECK(host_gpu_name(&gpus[0], ids, name, sizeof(name)) && !strcmp(name, "NVIDIA GeForce RTX 3060"));
	CHECK(host_gpu_name(&gpus[1], ids, name, sizeof(name)) && !strcmp(name, "AMD Radeon RX 6800/6800 XT / 6900 XT"));
	CHECK(host_gpu_name(&gpus[2], ids, name, sizeof(name)) && !strcmp(name, "Red Hat, Inc. Virtio 1.0 GPU"));
	CHECK(!host_gpu_name(&gpus[3], ids, name, sizeof(name)));
	// without pci.ids, or without an entry
	CHECK(host_gpu_name(&gpus[0], NULL, name, sizeof(name)) && !strcmp(name, "NVIDIA GPU"));
	CHECK(host_gpu_name(&gpus[4], ids, name, sizeof(name)) && !strcmp(name, "Intel GPU"));

	if (failures)
		return 1;
	printf("PASS\n");
	return 0;
}
