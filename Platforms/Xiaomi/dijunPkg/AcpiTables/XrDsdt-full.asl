/*
 * dijun (Xiaomi 15S Pro / XRING O1) ACPI DSDT v5 (10-Core SMP + 16 GiB RAM + HSS1 32-bit DMA)
 */
DefinitionBlock ("", "DSDT", 2, "XRINGO", "XRDJ_V08", 0x00000002)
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

        /* === UEFI v8 Overnight P1/P2/P3 Devices (full with xHCI) === */

        /* Suite: p1_gpu_dijun (GPU0) */
        Device (GPU0)
        {
            Name (_HID, "XRNG0925")
            Name (_UID, 0)
            Name (_STA, 0x0F)
            Name (_CCA, Zero)
            Name (_STR, Unicode ("Xiaomi 15S Pro ARM Immortalis-G925 MC16 GPU"))
        }

        /* Suite: p1_npu (NPU0) */
        Device (NPU0)
        {
            Name (_HID, "XRNG0400")
            Name (_UID, Zero)
            Name (_CCA, Zero)

            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }

            Name (_CRS, ResourceTemplate ()
            {

                Memory32Fixed (ReadWrite, 0xE9626000, 0x00001000)


                Memory32Fixed (ReadOnly, 0xE9400000, 0x00001000)


                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive)
                {
                    205, 206, 207
                }


                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive)
                {
                    209, 211
                }
            })
        }

        /* Suite: p2_batt (BATT) */
        Device (BATT)
        {
            Name (_HID, "XRNG2756")
            Name (_UID, 1)
            Name (_CCA, Zero)
            Name (_STR, Unicode ("Xiaomi 15S Pro Battery & SC6601A PD Controller"))

            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }

            Method (_CRS, 0, NotSerialized)
            {
                Name (RBUF, ResourceTemplate ()
                {
                    Memory32Fixed (ReadWrite, 0xEC10E000, 0x00001000)
                    Memory32Fixed (ReadWrite, 0xEC106000, 0x00001000)
                    Interrupt (ResourceConsumer, Level, ActiveHigh, Shared, , , ) { 174, 165 }
                })
                Return (RBUF)
            }
        }

        /* Suite: p2_bt (BTH0) */
        Device (BTH0)
        {
            Name (_HID, "XRNG663B")
            Name (_UID, 0)
            Name (_STA, 0x0F)
            Name (_CCA, Zero)
            Name (_STR, Unicode ("Xiaomi XRING O1 MediaTek MT6639 Bluetooth HCI Transport"))
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0xEC118000, 0x00001000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 176 }
            })
        }

        /* Suite: p3_btn (BTN0) */
        Device (BTN0)
        {
            Name (_HID, "XRNG0B01")
            Name (_UID, 0)
            Name (_CCA, 0)

            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }

            Name (_CRS, ResourceTemplate ()
            {

                Memory32Fixed (ReadWrite, 0xE0001000, 0x00001000)

                Interrupt (ResourceConsumer, Level, ActiveHigh, Shared) { 548 }
            })
        }

        /* Suite: p3_audio (AUD0) */
        Device (AUD0)
        {
            Name (_HID, "XRNG0A01")
            Name (_UID, 0)
            Name (_CCA, 0)

            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }

            Name (_CRS, ResourceTemplate ()
            {

                Memory32Fixed (ReadWrite, 0xE1310000, 0x00001000)

                Memory32Fixed (ReadWrite, 0xED014000, 0x00004000)

                Memory32Fixed (ReadWrite, 0xEC011000, 0x00001000)

                Memory32Fixed (ReadWrite, 0xEC100000, 0x00001000)

                Memory32Fixed (ReadWrite, 0xEC101000, 0x00001000)

                Memory32Fixed (ReadWrite, 0xEC102000, 0x00001000)

                Memory32Fixed (ReadWrite, 0xEC10D000, 0x00001000)

                Interrupt (ResourceConsumer, Level, ActiveHigh, Shared) { 378, 379, 380 }
            })
        }

        /* Suite: w2_rtc_thermal (RTCT) */
        Device (RTCT)
        {
            Name (_HID, "XRNG0C01")
            Name (_UID, 1)
            Name (_CCA, Zero)
            Name (_STR, Unicode ("Xiaomi 15S Pro PMIC RTC & Thermal/OPP Controller"))

            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }

            Method (_CRS, 0, NotSerialized)
            {
                Name (RBUF, ResourceTemplate ()
                {
                    Memory32Fixed (ReadWrite, 0xEB008000, 0x00004000)
                })
                Return (RBUF)
            }
        }
    }
}
