DefinitionBlock ("", "DSDT", 2, "SYLE", "WINGUEST", 1) {
    Scope (\_SB) {
        Device (PCI0) {
            Name (_HID, EisaId ("PNP0A03"))
            Name (_UID, Zero)
            Name (_CRS, ResourceTemplate () {
                WordBusNumber (ResourceProducer, MinFixed, MaxFixed, PosDecode,
                    0, 0, 0, 0, 1)
                DWordIO (ResourceProducer, MinFixed, MaxFixed, PosDecode, EntireRange,
                    0, 0xc000, 0xdfff, 0, 0x2000)
            })
            Name (_PRT, Package () { Package () { 0x0003FFFF, 0, Zero, 5 } })
        }
    }
}
