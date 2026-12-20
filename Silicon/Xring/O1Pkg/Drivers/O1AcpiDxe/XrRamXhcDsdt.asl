DefinitionBlock ("", "DSDT", 2, "XRINGO", "XRRAMXHC", 0x00000001)
{
    Scope (\_SB)
    {
        Device (CPU0)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, Zero)
            Name (_STA, 0x0F)
        }

        Device (PWRB)
        {
            Name (_HID, EisaId ("PNP0C0C"))
            Name (_STA, 0x0F)
        }

        Device (XHC0)
        {
            Name (_HID, "PNP0D10")
            Name (_CCA, One)
            Name (_STR, Unicode ("XRING O1 USB 3.0 Host Controller"))
            Name (_CRS, ResourceTemplate ()
            {
                QWordMemory (ResourceConsumer, PosDecode, MinNotFixed,
                    MaxNotFixed, NonCacheable, ReadWrite,
                    0x0000000000000000, 0x00000000E1AC0000, 0x00000000E1ACFFFF,
                    0x0000000000000000, 0x0000000000010000)
                Interrupt (ResourceConsumer, Level, ActiveLow, Exclusive) { 80 }
            })
        }
    }
}
