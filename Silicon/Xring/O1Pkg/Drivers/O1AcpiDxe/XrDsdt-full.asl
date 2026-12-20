/*
 * jinghu (Xiaomi Pad 7 Ultra / XRING O1) ACPI DSDT v78 (10-Core SMP + 12 GiB RAM + HSS1 32-bit DMA)
 */
DefinitionBlock ("", "DSDT", 2, "XRINGO", "XRJH_V78", 0x00000001)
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
            Name (_HID, "XRNG9916")
            Name (_UID, 0)
            Name (_STA, 0x0F)
            Name (_CCA, Zero)
            Name (_STR, Unicode ("Xiaomi Pad 7 Ultra Goodix Berlin Touch Screen"))
        }

        Device (WIFI)
        {
            Name (_HID, "XRNG6639")
            Name (_UID, 0)
            Name (_STA, 0x0F)
            Name (_CCA, Zero)
            Name (_STR, Unicode ("Xiaomi Pad 7 Ultra MediaTek MT6639 Wi-Fi 7 Adapter"))
        }
        Device (DPU0)
        {
            Name (_HID, "XRNGD001")
            Name (_UID, 0)
            Name (_STA, 0x0F)
            Name (_CCA, Zero)
            Name (_STR, Unicode ("Xiaomi Pad 7 Ultra XRING O1 120Hz OLED Display"))
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0xE7000000, 0x00020000)
                Memory32Fixed (ReadWrite, 0xE8081000, 0x00001000)
                Memory32Fixed (ReadWrite, 0xE8181000, 0x00001000)
            })
        }

        Device (GPU0)
        {
            Name (_HID, "XRNG0925")
            Name (_UID, 0)
            Name (_STA, 0x0F)
            Name (_CCA, Zero)
            Name (_STR, Unicode ("Xiaomi Pad 7 Ultra ARM Immortalis-G925 MC16 GPU"))
        }

        /* --- Overnight Suite: p1_npu (XRNG0400) --- */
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

        /* --- Overnight Suite: p2_batt (XRNG2756) --- */
        Device (BATT)
            {
                Name (_HID, "XRNG2756")
                Name (_UID, 0)
                Name (_CCA, Zero)
                Name (_STR, Unicode ("Xiaomi Pad 7 Ultra Battery & SC6601A PD Controller"))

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

                        Memory32Fixed (ReadWrite, 0xEC109000, 0x00001000)


                        Interrupt (ResourceConsumer, Level, ActiveHigh, Shared, , , ) { 174, 165, 169 }
                    })
                    Return (RBUF)
                }
            }

        /* --- Overnight Suite: p2_bt (XRNG663B) --- */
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

        /* --- Overnight Suite: p2_pen_jinghu (XRNG9917) --- */
        Device (PEN0)
        {
            Name (_HID, "XRNG9917")
            Name (_UID, 0)
            Name (_CCA, 0)

            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }

            Name (_CRS, ResourceTemplate ()
            {
                // Exclusive I2C4 Controller for SC9625 read-only probe (0xEC104000)
                // Note: Shared SPI9 (0xE1507000) belongs to o1touch.sys (XRNG9916) and is NOT claimed here to avoid PnP Code 12.
                Memory32Fixed (ReadWrite, 0xEC104000, 0x00001000)
            })

            Name (_DSD, Package ()
            {
                ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
                Package ()
                {
                    Package () { "goodix,panel-max-x", 21360 },
                    Package () { "goodix,panel-max-y", 32000 },
                    Package () { "goodix,panel-max-p", 8192 },
                    Package () { "display-rotation", 3 },
                    Package () { "sc9625-i2c-addr", 0x60 },
                    Package () { "fm19511-i2c-addr", 0x57 },
                }
            })
        }

        /* --- Overnight Suite: p3_btn (XRNG0B01) --- */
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

        /* --- Overnight Suite: p3_audio (XRNG0A01) --- */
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

        /* --- Overnight Suite: w2_rtc_thermal (XRNG0C01) --- */
        Device (RTCT)
            {
                Name (_HID, "XRNG0C01")
                Name (_UID, 0)
                Name (_CCA, Zero)
                Name (_STR, Unicode ("Xiaomi Pad 7 Ultra PMIC RTC & Thermal/OPP Controller"))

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

        /* --- Overnight Suite: w2_pogo_jinghu (XRNG8030) --- */
        Device (POG0)
        {
            Name (_HID, "XRNG8030")
            Name (_UID, 0)
            Name (_CCA, 0)

            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }

            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0xEC10A000, 0x00001000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 170 }
            })

            Name (_DSD, Package ()
            {
                ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
                Package ()
                {
                    Package () { "nanosic,i2c-addr", 0x4C },
                    Package () { "nanosic,irq-gpio", 50 },
                    Package () { "nanosic,sleep-gpio", 51 },
                    Package () { "nanosic,reset-gpio", 56 },
                    Package () { "nanosic,status-gpio", 57 },
                    Package () { "nanosic,i2c-ls-en-gpio", 88 },
                    Package () { "touchpad,max-x", 3683 },
                    Package () { "touchpad,max-y", 2175 },
                }
            })
        }

        /* --- Overnight Suite: w2_hall_jinghu (XRNG0D01) --- */
        Device (HAL0)
            {
                Name (_HID, "XRNG0D01")
                Name (_UID, 0)
                Name (_CCA, Zero)
                Name (_STR, Unicode ("Xiaomi Pad 7 Ultra Magnetic Hall Cover & SensorHub Probe"))

                Method (_STA, 0, NotSerialized)
                {
                    Return (0x0F)
                }
            }


    }
}
