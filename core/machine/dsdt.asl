// What the PC with the `nt` profile consists of, for systems with ACPI. tools/build_acpi.sh makes dsdt.inc from it.
// Only things that the interpreter of Windows 2000 knows (ACPI 1.0). Cards on the PCI bus are found by their numbers, without this table.
DefinitionBlock ("dsdt.aml", "DSDT", 1, "EMU386", "EMU386NT", 1)
{
    Scope (\_PR) { Processor (CPU0, 0, 0, 0) {} }

    // Values for the control register: working, and switched off
    Name (\_S0, Package (4) { 5, 5, 0, 0 })
    Name (\_S5, Package (4) { 0, 0, 0, 0 })

    Scope (\_SB)
    {
        Device (PCI0)
        {
            Name (_HID, EisaId ("PNP0A03"))
            Name (_ADR, 0)
            Name (_UID, 0)
            Name (_CRS, ResourceTemplate ()
            {
                WordBusNumber (ResourceProducer, MinFixed, MaxFixed, PosDecode, 0, 0, 0xFF, 0, 0x100)
                IO (Decode16, 0x0CF8, 0x0CF8, 1, 8)
                WordIO (ResourceProducer, MinFixed, MaxFixed, PosDecode, EntireRange, 0, 0, 0x0CF7, 0, 0x0CF8)
                WordIO (ResourceProducer, MinFixed, MaxFixed, PosDecode, EntireRange, 0, 0x0D00, 0xFFFF, 0, 0xF300)
                DWordMemory (ResourceProducer, PosDecode, MinFixed, MaxFixed, Cacheable, ReadWrite, 0, 0x000A0000, 0x000BFFFF, 0, 0x00020000)
                DWordMemory (ResourceProducer, PosDecode, MinFixed, MaxFixed, NonCacheable, ReadWrite, 0, 0xE0000000, 0xFEBFFFFF, 0, 0x1EC00000)
            })

            // Slot, pin, link. The pins of each slot begin one link further
#define SLOT(n, a, b, c, d) Package (4) { n, 0, a, 0 }, Package (4) { n, 1, b, 0 }, Package (4) { n, 2, c, 0 }, Package (4) { n, 3, d, 0 }
            Name (_PRT, Package ()
            {
                SLOT (0x0001FFFF, LNKA, LNKB, LNKC, LNKD),
                SLOT (0x0002FFFF, LNKB, LNKC, LNKD, LNKA),
                SLOT (0x0003FFFF, LNKC, LNKD, LNKA, LNKB),
                SLOT (0x0004FFFF, LNKD, LNKA, LNKB, LNKC),
                SLOT (0x0005FFFF, LNKA, LNKB, LNKC, LNKD),
                SLOT (0x0006FFFF, LNKB, LNKC, LNKD, LNKA),
                SLOT (0x0007FFFF, LNKC, LNKD, LNKA, LNKB),
                SLOT (0x0008FFFF, LNKD, LNKA, LNKB, LNKC)
            })

            Device (ISA)
            {
                Name (_ADR, 0x00010000)
                OperationRegion (ROUT, PCI_Config, 0x60, 4)
                Field (ROUT, ByteAcc, NoLock, Preserve) { RTA, 8, RTB, 8, RTC, 8, RTD, 8 }

                Device (PIC)
                {
                    Name (_HID, EisaId ("PNP0000"))
                    Name (_CRS, ResourceTemplate () { IO (Decode16, 0x20, 0x20, 1, 2) IO (Decode16, 0xA0, 0xA0, 1, 2) IO (Decode16, 0x4D0, 0x4D0, 1, 2) IRQNoFlags () { 2 } })
                }
                Device (TIMR)
                {
                    Name (_HID, EisaId ("PNP0100"))
                    Name (_CRS, ResourceTemplate () { IO (Decode16, 0x40, 0x40, 1, 4) IRQNoFlags () { 0 } })
                }
                Device (DMAC)
                {
                    Name (_HID, EisaId ("PNP0200"))
                    Name (_CRS, ResourceTemplate ()
                    {
                        IO (Decode16, 0x00, 0x00, 1, 0x10) IO (Decode16, 0x81, 0x81, 1, 3) IO (Decode16, 0x87, 0x87, 1, 1)
                        IO (Decode16, 0x89, 0x89, 1, 3) IO (Decode16, 0x8F, 0x8F, 1, 1) IO (Decode16, 0xC0, 0xC0, 1, 0x20)
                        DMA (Compatibility, NotBusMaster, Transfer8, ) { 4 }
                    })
                }
                Device (CMOS)
                {
                    Name (_HID, EisaId ("PNP0B00"))
                    Name (_CRS, ResourceTemplate () { IO (Decode16, 0x70, 0x70, 1, 2) IRQNoFlags () { 8 } })
                }
                Device (SPKR)
                {
                    Name (_HID, EisaId ("PNP0800"))
                    Name (_CRS, ResourceTemplate () { IO (Decode16, 0x61, 0x61, 1, 1) })
                }
                Device (COPR)
                {
                    Name (_HID, EisaId ("PNP0C04"))
                    Name (_CRS, ResourceTemplate () { IO (Decode16, 0xF0, 0xF0, 1, 0x10) IRQNoFlags () { 13 } })
                }
                Device (KEYB)
                {
                    Name (_HID, EisaId ("PNP0303"))
                    Name (_CRS, ResourceTemplate () { IO (Decode16, 0x60, 0x60, 1, 1) IO (Decode16, 0x64, 0x64, 1, 1) IRQNoFlags () { 1 } })
                }
                Device (MOUS)
                {
                    Name (_HID, EisaId ("PNP0F13"))
                    Name (_CRS, ResourceTemplate () { IRQNoFlags () { 12 } })
                }
                Device (FLOP)
                {
                    Name (_HID, EisaId ("PNP0700"))
                    Name (_CRS, ResourceTemplate ()
                    {
                        IO (Decode16, 0x3F2, 0x3F2, 0, 4) IO (Decode16, 0x3F7, 0x3F7, 0, 1) IRQNoFlags () { 6 }
                        DMA (Compatibility, NotBusMaster, Transfer8, ) { 2 }
                    })
                }
                Device (BORD)  // ports that no driver may use: POST code, A20 gate, power management, and those between the BIOS and the emulator
                {
                    Name (_HID, EisaId ("PNP0C02"))
                    Name (_CRS, ResourceTemplate ()
                    {
                        IO (Decode16, 0x80, 0x80, 1, 1) IO (Decode16, 0x92, 0x92, 1, 1) IO (Decode16, 0xB2, 0xB2, 1, 2)
                        IO (Decode16, 0x402, 0x402, 1, 1) IO (Decode16, 0x510, 0x510, 1, 2) IO (Decode16, 0x8900, 0x8900, 1, 2)
                        IO (Decode16, 0x600, 0x600, 1, 0x40)
                    })
                }
            }
        }

        // The four interrupt lines of the PCI bus, and which interrupt each one leads to. Bit 7: to none
#define LINK(name, number, route) \
        Device (name) \
        { \
            Name (_HID, EisaId ("PNP0C0F")) \
            Name (_UID, number) \
            Name (_PRS, ResourceTemplate () { IRQ (Level, ActiveLow, Shared) { 5, 9, 10, 11 } }) \
            Name (NOW, ResourceTemplate () { IRQ (Level, ActiveLow, Shared, LINE) { 11 } }) \
            Method (_STA, 0, NotSerialized) { If (And (\_SB.PCI0.ISA.route, 0x80)) { Return (0x09) } Return (0x0B) } \
            Method (_DIS, 0, NotSerialized) { Or (\_SB.PCI0.ISA.route, 0x80, \_SB.PCI0.ISA.route) } \
            Method (_CRS, 0, NotSerialized) \
            { \
                CreateWordField (NOW, 1, MASK) \
                Store (0, MASK) \
                If (LNot (And (\_SB.PCI0.ISA.route, 0x80))) { Store (ShiftLeft (1, And (\_SB.PCI0.ISA.route, 15)), MASK) } \
                Return (NOW) \
            } \
            Method (_SRS, 1, NotSerialized) \
            { \
                CreateWordField (Arg0, 1, WANT) \
                FindSetRightBit (WANT, Local0) \
                If (Local0) { Subtract (Local0, 1, \_SB.PCI0.ISA.route) } \
            } \
        }
        LINK (LNKA, 1, RTA)
        LINK (LNKB, 2, RTB)
        LINK (LNKC, 3, RTC)
        LINK (LNKD, 4, RTD)
    }
}
