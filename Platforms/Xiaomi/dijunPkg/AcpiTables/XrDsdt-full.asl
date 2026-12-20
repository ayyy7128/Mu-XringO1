/*
 * dijun (Xiaomi 15S Pro / XRING O1) ACPI DSDT v5 (10-Core SMP + 16 GiB RAM + HSS1 32-bit DMA)
 */
DefinitionBlock ("", "DSDT", 2, "XRINGO", "XRDJ_V06", 0x00000001)
{
    Scope (\_SB)
    {
        Device (CPU0)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 0)
            Name (_STA, 0x0F)
        }

        Device (CPU1)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 1)
            Name (_STA, 0x0F)
        }

        Device (CPU2)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 2)
            Name (_STA, 0x0F)
        }

        Device (CPU3)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 3)
            Name (_STA, 0x0F)
        }

        Device (CPU4)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 4)
            Name (_STA, 0x0F)
        }

        Device (CPU5)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 5)
            Name (_STA, 0x0F)
        }

        Device (CPU6)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 6)
            Name (_STA, 0x0F)
        }

        Device (CPU7)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 7)
            Name (_STA, 0x0F)
        }

        Device (CPU8)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 8)
            Name (_STA, 0x0F)
        }

        Device (CPU9)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 9)
            Name (_STA, 0x0F)
        }

        Device (PWRB)
        {
            Name (_HID, EisaId ("PNP0C0C"))
            Name (_STA, 0x0F)
        }

        Device (URTC)
        {
            Name (_HID, EisaId ("PNP0B00"))
            Name (_UID, 0)
            Name (_CCA, Zero)
            Name (_CRS, ResourceTemplate ()
            {
                QWordMemory (ResourceConsumer, PosDecode, MinNotFixed,
                    MaxNotFixed, NonCacheable, ReadWrite,
                    0x0000000000000000, 0x00000000E0008000, 0x00000000E0008FFF,
                    0x0000000000000000, 0x0000000000001000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 348 }
            })
        }

        /*
         * HSS1 bus container restricting non-SMMU DWC3 xHCI DMA to 32-bit (< 4 GiB)
         * when full 16 GiB RAM (0x1_0000_0000..0x3_FFFF_DFFF) is enabled.
         */
        Device (HS1B)
        {
            Name (_HID, "ACPI0004")
            Name (_UID, 0)
            Name (_CCA, Zero)
            Name (_CRS, ResourceTemplate ()
            {
                QWordMemory (ResourceProducer, PosDecode, MinFixed,
                    MaxFixed, NonCacheable, ReadWrite,
                    0x0000000000000000, 0x00000000E1AC0000, 0x00000000E1ACFFFF,
                    0x0000000000000000, 0x0000000000010000)
            })
            Name (_DMA, ResourceTemplate ()
            {
                QWordMemory (ResourceConsumer, PosDecode, MinFixed,
                    MaxFixed, NonCacheable, ReadWrite,
                    0x0000000000000000, 0x0000000000000000, 0x00000000FFFFFFFF,
                    0x0000000000000000, 0x0000000100000000)
            })

            Device (XHC0)
            {
                Name (_HID, "PNP0D10")
                Name (_UID, 0)
                Name (_CCA, Zero)
                Name (_STR, Unicode ("XRING O1 USB 3.0 Host Controller"))
                Name (_CRS, ResourceTemplate ()
                {
                    QWordMemory (ResourceConsumer, PosDecode, MinNotFixed,
                        MaxNotFixed, NonCacheable, ReadWrite,
                        0x0000000000000000, 0x00000000E1AC0000, 0x00000000E1ACFFFF,
                        0x0000000000000000, 0x0000000000010000)
                    Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 80 }
                })
            }
        }

        Device (UFS0)
        {
            Name (_HID, "QCOM24A5")
            Name (_UID, 0)
            Name (_STA, 0x0F)
            Name (_CCA, Zero)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0xE1A40000, 0x0001C000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 75 }
            })

            Device (DEV0)
            {
                Name (_ADR, 8)
                Name (_RMV, 0)
            }
        }
        Device (TCHP)
        {
            Name (_HID, "XRNG3910")
            Name (_UID, 0)
            Name (_STA, 0x0F)
            Name (_CCA, Zero)
            Name (_STR, Unicode ("Xiaomi 15S Pro Synaptics S3910 Touch Screen"))
        }

        Device (WIFI)
        {
            Name (_HID, "XRNG6639")
            Name (_UID, 0)
            Name (_STA, 0x0F)
            Name (_CCA, Zero)
            Name (_STR, Unicode ("Xiaomi 15S Pro MediaTek MT6639 Wi-Fi 7 Adapter"))
        }
    }
}
