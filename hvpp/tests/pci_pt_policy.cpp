#include "../pci_pt_policy.hpp"

#include <cassert>
#include <cstring>
#include <initializer_list>

int main() {
    using namespace syle;
    static_assert(pci_pt_is_nvme(0x010802));
    static_assert(pci_pt_is_xhci(0x0c0330));
    static_assert(pci_pt_scan_pass(0x010802, false) == 0);
    static_assert(pci_pt_scan_pass(0x010802, true) == 1);
    assert(syle_pci_pt_is_nvme(0x010802) && !syle_pci_pt_is_nvme(0x010801));
    assert(syle_pci_pt_is_xhci(0x0c0330) && !syle_pci_pt_is_xhci(0x0c0320));
    assert(syle_pci_pt_scan_pass(0x020000, false) == 1);

    constexpr unsigned slots[] = {4, 5, 6, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20};
    for (unsigned n = 0; n < 16; ++n) {
        assert(pci_pt_guest_slot(n) == slots[n]);
        assert(syle_pci_pt_guest_slot(n) == slots[n]);
    }
    assert(syle_pci_pt_guest_slot(16) == 0 && syle_pci_pt_guest_slot(UINT32_MAX) == 0);

    syle_pci_pt_candidate c{.bus = 0, .dev = 1, .fn = 0, .header_type = 0x80, .class_code = 0x010802,
                             .is_host_boot_controller = false, .has_msi_or_msix = true, .dma_supported = true};
    const auto expect = [&](syle_pci_pt_owner owner, const char *reason, unsigned count = 0, unsigned irqs = 0) {
        assert(pci_pt_classify_device(c, count, 16, irqs, 48) == owner);
        const auto abi_owner = syle_pci_pt_classify_device(&c, count, 16, irqs, 48);
        assert(abi_owner == owner);
        assert(std::strcmp(syle_pci_pt_owner_reason(abi_owner), reason) == 0);
    };
    expect(SYLE_PCI_OWNER_GUEST, "guest", 15, 47);
    c.is_host_boot_controller = true;
    expect(SYLE_PCI_OWNER_HOST_STORAGE, "host-storage", 16, 48);
    c.is_host_boot_controller = false;
    c.header_type = 0x81;
    expect(SYLE_PCI_OWNER_HOST_BRIDGE, "host-bridge");
    c.header_type = 0;
    c.class_code = 0x060400;
    expect(SYLE_PCI_OWNER_HOST_BRIDGE, "host-bridge");
    c.class_code = 0x030000;
    expect(SYLE_PCI_OWNER_DISPLAY, "display-backend-required");
    for (const auto cls : {0x080000u, 0x050000u, 0x0b0000u}) {
        c.class_code = cls;
        expect(SYLE_PCI_OWNER_HOST_PLATFORM, "host-platform");
    }
    c.class_code = 0x010802;
    c.has_msi_or_msix = false;
    expect(SYLE_PCI_OWNER_NO_MSI, "MSI-or-MSIX-required", 16, 48);
    c.has_msi_or_msix = true;
    expect(SYLE_PCI_OWNER_CAPACITY, "capacity", 16, 48);
    expect(SYLE_PCI_OWNER_CAPACITY, "capacity", 17, 0);
    expect(SYLE_PCI_OWNER_IRQ_CAPACITY, "irq-capacity", 0, 48);
    expect(SYLE_PCI_OWNER_IRQ_CAPACITY, "irq-capacity", 0, 49);
    c.dma_supported = false;
    expect(SYLE_PCI_OWNER_NO_DMA, "DMA-domain-unavailable");
    assert(syle_pci_pt_classify_device(nullptr, 0, 16, 0, 48) == SYLE_PCI_OWNER_HOST_PLATFORM);
}
