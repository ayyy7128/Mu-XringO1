#include <Library/MemoryMapLib.h>

//
// Memory map for Xiaomi Pad 7S Pro (violin / O81A / XRING O1, 12 GiB LPDDR5X)
// Verified against live FDT (/sys/firmware/fdt) & /proc/iomem (device/REPORT.md):
//   Bank 0: 0x000000000 .. 0x0C0000000 (3 GiB, contains BL31/TEE/XRSE/XHEE/ADSP/DPU/WiFi carveouts)
//   Bank 1: 0x100000000 .. 0x300000000 (8 GiB, clean contiguous except last 8 KiB border_prot_mem1)
//   Bank 2: 0x800000000 .. 0x840000000 (1 GiB, reserved above 0x805678000, omitted)
//
// Usable Conventional RAM exposed to Windows (~9.45 GiB; OS2+OS3+OS4 universal safe layout; SMBIOS reports 12.0 GB):
//   0x011400000..0x020000000 : Low RAM 1  (236.00 MiB, avoids HyperOS 4 early carveout & Display Reserved @ 0x20000000)
//   0x04A400000..0x05DC80000 : Low RAM 1B (312.50 MiB, stops strictly before rsv_mem_wifi_dma @ 0x5DC80000)
//   0x075810000..0x0A0000000 : Low RAM 2  (679.94 MiB, after HyperOS 2 88 MiB XHEE @ 0x70010000..0x75810000)
//   0x0A1100000..0x0B4000000 : Low RAM 3  (303.00 MiB, 1 MiB after secure_dtb @ 0xA1000000, TZASC-safe)
//   0x104000000..0x10C000000 : DXE Heap   (128.00 MiB)
//   0x10C000000..0x2FFFFE000 : Main RAM   (7.8125 GiB, stops strictly before border_prot_mem1 @ 0x2FFFFE000)
//
STATIC
EFI_MEMORY_REGION_DESCRIPTOR
gMemoryDescriptor[] = {
  // Name,                Address,        Length,         HobOption, ResourceType, ResourceAttribute, MemoryType, ArmAttribute

  // UEFI Core & Main System RAM (Bank 1: 8 GiB)
  {"UEFI FD",             0x100000000ULL, 0x00400000ULL,  AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
  {"UEFI Stack",          0x100400000ULL, 0x00040000ULL,  AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"UEFI Handoff",        0x100440000ULL, 0x03BC0000ULL,  AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
  {"DXE Heap",            0x104000000ULL, 0x08000000ULL,  AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
  {"System RAM Main",     0x10C000000ULL, 0x1F3FFE000ULL, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},

  // Bank 0 Clean/Inherited Regions (< 4 GiB, OS2+OS3+OS4 universal safe intersection)
  {"Android Kernel",      0x000200000ULL, 0x007E00000ULL, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK},
  {"Boot FDT",            0x008000000ULL, 0x00400000ULL,  AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
  {"Boot Initrd",         0x00A000000ULL, 0x02000000ULL,  AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
  {"Low RAM 1",           0x011400000ULL, 0x00EC00000ULL, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
  {"Display Reserved",    0x020000000ULL, 0x014200000ULL, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, UNCACHED_UNBUFFERED_XN},
  {"Low RAM 1B",          0x04A400000ULL, 0x013880000ULL, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
  {"Low RAM 2",           0x075810000ULL, 0x02A7F0000ULL, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
  {"PStore",              0x0A0000000ULL, 0x00100000ULL,  AddMem, MEM_RES, UNCACHED_UNBUFFERED, Reserv, UNCACHED_UNBUFFERED_XN},
  {"Low RAM 3",           0x0A1100000ULL, 0x012F00000ULL, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},

  // MMIO Register Regions (Xring O1)
  {"SPMI_CTRL",           0x0E0000000ULL, 0x00100000ULL,  AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"HSS2_IOC",            0x0CF000000ULL, 0x00001000ULL,  AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"HSS2_IOM",            0x0CF001000ULL, 0x00001000ULL,  AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"LPIS_ACTRL",          0x0E1508000ULL, 0x00001000ULL,  AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"USB_COMBO_TCA",       0x0E1800000ULL, 0x00080000ULL,  AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"USB_SCTRL",           0x0E1890000ULL, 0x00010000ULL,  AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"DWC_UFS",             0x0E1A00000ULL, 0x00100000ULL,  AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"USB3_CORE",           0x0E1AC0000ULL, 0x00010000ULL,  AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"CSI_IOC",             0x0E6603000ULL, 0x00001000ULL,  AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"DPU_KMS",             0x0E7000000ULL, 0x00100000ULL,  AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"GIC_DIST_REDIST",     0x0EBC00000ULL, 0x00400000ULL,  AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"PERI_CRG_WDT",        0x0EC000000ULL, 0x00200000ULL,  AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
};

VOID
GetMemoryMap (
  OUT EFI_MEMORY_REGION_DESCRIPTOR **MemoryDescriptor,
  OUT UINT8                         *MemoryDescriptorCount)
{
  *MemoryDescriptor      = gMemoryDescriptor;
  *MemoryDescriptorCount = ARRAY_SIZE (gMemoryDescriptor);
}
