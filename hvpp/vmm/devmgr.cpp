#include "devmgr.hpp"

#include "../pci_pt_policy.h"

namespace syle {

    namespace {

        static_assert(static_cast<unsigned>(devmgr::pci_owner::guest) == SYLE_PCI_OWNER_GUEST);
        static_assert(static_cast<unsigned>(devmgr::pci_owner::host_storage) == SYLE_PCI_OWNER_HOST_STORAGE);
        static_assert(static_cast<unsigned>(devmgr::pci_owner::host_bridge) == SYLE_PCI_OWNER_HOST_BRIDGE);
        static_assert(static_cast<unsigned>(devmgr::pci_owner::display) == SYLE_PCI_OWNER_DISPLAY);
        static_assert(static_cast<unsigned>(devmgr::pci_owner::host_platform) == SYLE_PCI_OWNER_HOST_PLATFORM);
        static_assert(static_cast<unsigned>(devmgr::pci_owner::no_msi) == SYLE_PCI_OWNER_NO_MSI);
        static_assert(static_cast<unsigned>(devmgr::pci_owner::capacity) == SYLE_PCI_OWNER_CAPACITY);
        static_assert(static_cast<unsigned>(devmgr::pci_owner::irq_capacity) == SYLE_PCI_OWNER_IRQ_CAPACITY);
        static_assert(static_cast<unsigned>(devmgr::pci_owner::no_dma) == SYLE_PCI_OWNER_NO_DMA);

        constexpr devmgr::pci_candidate from_c_candidate(const syle_pci_pt_candidate &c) noexcept {
            return {
                c.bus,
                c.dev,
                c.fn,
                c.header_type,
                c.class_code,
                c.is_host_boot_controller,
                c.has_msi_or_msix,
                c.dma_supported,
            };
        }

        constexpr syle_pci_pt_owner to_c_owner(devmgr::pci_owner o) noexcept {
            return static_cast<syle_pci_pt_owner>(o);
        }

        constexpr devmgr::pci_owner from_c_owner(syle_pci_pt_owner o) noexcept {
            switch (o) {
                case SYLE_PCI_OWNER_GUEST:
                    return devmgr::pci_owner::guest;
                case SYLE_PCI_OWNER_HOST_STORAGE:
                    return devmgr::pci_owner::host_storage;
                case SYLE_PCI_OWNER_HOST_BRIDGE:
                    return devmgr::pci_owner::host_bridge;
                case SYLE_PCI_OWNER_DISPLAY:
                    return devmgr::pci_owner::display;
                case SYLE_PCI_OWNER_HOST_PLATFORM:
                    return devmgr::pci_owner::host_platform;
                case SYLE_PCI_OWNER_NO_MSI:
                    return devmgr::pci_owner::no_msi;
                case SYLE_PCI_OWNER_CAPACITY:
                    return devmgr::pci_owner::capacity;
                case SYLE_PCI_OWNER_IRQ_CAPACITY:
                    return devmgr::pci_owner::irq_capacity;
                case SYLE_PCI_OWNER_NO_DMA:
                    return devmgr::pci_owner::no_dma;
            }
            return devmgr::pci_owner::host_platform;
        }

        template <typename Entry>
        void run_discovery_impl(const Entry *entries, unsigned count, uint32_t skip_flags_mask, bool has_boot,
                                uint8_t boot_bus, uint8_t boot_dev, uint8_t boot_fn, devmgr::pci_visit_fn visit,
                                void *ctx) noexcept {
            if (!entries || !visit)
                return;
            for (unsigned pass = 0; pass < 2u; ++pass) {
                for (unsigned i = 0; i < count; ++i) {
                    const auto &e = entries[i];
                    if (e.flags & skip_flags_mask)
                        continue;
                    const bool host_boot = devmgr::is_boot_bdf(has_boot, boot_bus, boot_dev, boot_fn, e.bdf);
                    if (devmgr::scan_pass(e.class_revision >> 8u, host_boot) == pass)
                        visit(i, host_boot, ctx);
                }
            }
        }

    }  // namespace

    devmgr::pci_owner devmgr::classify_device(const pci_candidate &cand, unsigned assigned_count, unsigned max_devs,
                                              unsigned irqs_used, unsigned max_irqs) noexcept {
        const unsigned base_class = cand.class_code >> 16;
        if (cand.is_host_boot_controller)
            return pci_owner::host_storage;
        if ((cand.header_type & 0x7fu) != 0 || base_class == 6)
            return pci_owner::host_bridge;
        if (base_class == 3)
            return pci_owner::display;
        if (base_class == 8 || base_class == 5 || base_class == 11)
            return pci_owner::host_platform;
        if (!cand.has_msi_or_msix)
            return pci_owner::no_msi;
        if (assigned_count >= max_devs || !guest_slot(assigned_count))
            return pci_owner::capacity;
        if (irqs_used >= max_irqs)
            return pci_owner::irq_capacity;
        if (!cand.dma_supported)
            return pci_owner::no_dma;
        return pci_owner::guest;
    }

    const char *devmgr::owner_reason(pci_owner owner) noexcept {
        switch (owner) {
            case pci_owner::guest:
                return "guest";
            case pci_owner::host_storage:
                return "host-storage";
            case pci_owner::host_bridge:
                return "host-bridge";
            case pci_owner::display:
                return "display-backend-required";
            case pci_owner::host_platform:
                return "host-platform";
            case pci_owner::no_msi:
                return "MSI-or-MSIX-required";
            case pci_owner::capacity:
                return "capacity";
            case pci_owner::irq_capacity:
                return "irq-capacity";
            case pci_owner::no_dma:
                return "DMA-domain-unavailable";
        }
        return "host-platform";
    }

    unsigned devmgr::guest_slot(unsigned index) noexcept {
        constexpr unsigned slots[] = {4, 5, 6, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20};
        return index < sizeof(slots) / sizeof(slots[0]) ? slots[index] : 0;
    }

    void devmgr::run_discovery_passes(const pci_inv_entry *entries, unsigned count, uint32_t skip_flags_mask,
                                      bool has_boot, uint8_t boot_bus, uint8_t boot_dev, uint8_t boot_fn,
                                      pci_visit_fn visit, void *ctx) noexcept {
        run_discovery_impl(entries, count, skip_flags_mask, has_boot, boot_bus, boot_dev, boot_fn, visit, ctx);
    }

    /* Out-of-line C++ ABI forwarders preserving binary compatibility with hvpp/pci_pt_policy.h. */
    syle_pci_pt_owner pci_pt_classify_device(const syle_pci_pt_candidate &cand, unsigned assigned_count,
                                             unsigned max_devs, unsigned irqs_used, unsigned max_irqs) noexcept {
        return to_c_owner(devmgr::classify_device(from_c_candidate(cand), assigned_count, max_devs, irqs_used,
                                                  max_irqs));
    }

    const char *pci_pt_owner_reason(syle_pci_pt_owner owner) noexcept {
        return devmgr::owner_reason(from_c_owner(owner));
    }

    unsigned pci_pt_guest_slot(unsigned index) noexcept {
        return devmgr::guest_slot(index);
    }

    void pci_pt_run_discovery_passes(const syle_pci_pt_inv_entry *entries, unsigned count, uint32_t skip_flags_mask,
                                     bool has_boot, uint8_t boot_bus, uint8_t boot_dev, uint8_t boot_fn,
                                     syle_pci_pt_discover_visit_fn visit, void *ctx) noexcept {
        run_discovery_impl(entries, count, skip_flags_mask, has_boot, boot_bus, boot_dev, boot_fn, visit, ctx);
    }

    bool devmgr::bind_backend(const dev_backend_ops &ops, void *ctx) noexcept {
        if (_busy || !ops.assign || !ops.try_revoke)
            return false;
        for (size_t i = 0; i < _count; ++i) {
            if (_devs[i].state != dev_state::available)
                return false;
        }
        _ops = ops;
        _ctx = ctx;
        return true;
    }

    bool devmgr::reg(const dev_desc *devs, unsigned cnt) noexcept {
        if (_busy || !devs || !cnt || cnt > kMaxDevs - _count)
            return false;
        // Validate all entries before mutating (atomic all-or-nothing).
        for (unsigned i = 0; i < cnt; ++i) {
            for (size_t j = 0; j < _count; ++j) {
                if (_devs[j].desc.bdf == devs[i].bdf)
                    return false;
            }
            for (unsigned k = 0; k < i; ++k) {
                if (devs[k].bdf == devs[i].bdf)
                    return false;
            }
        }
        for (unsigned i = 0; i < cnt; ++i) {
            _devs[_count++] = {devs[i], dev_state::available, 0, 0, 0};
        }
        return true;
    }

    bool devmgr::assign(uint64_t vm_id, uint16_t bdf, pt_grant &out) noexcept {
        if (_busy || !_ops.assign || !vm_id)
            return false;
        size_t idx = kMaxDevs;
        uint32_t used_slots = 0;
        for (size_t i = 0; i < _count; ++i) {
            if (_devs[i].desc.bdf == bdf)
                idx = i;
            if (_devs[i].vm_id == vm_id && _devs[i].state != dev_state::available && _devs[i].gslot < kMaxGuestSlots)
                used_slots |= (UINT32_C(1) << _devs[i].gslot);
        }
        if (idx == kMaxDevs)
            return false;
        auto &d = _devs[idx];
        if (d.state != dev_state::available)
            return false;
        // Internal VMM policy: never pass through host-reserved or boot-critical devices.
        if (d.desc.flags & (dev_desc::kFlagHostReserved | dev_desc::kFlagBoot))
            return false;

        uint8_t gslot = kMaxGuestSlots;
        for (uint8_t s = 0; s < kMaxGuestSlots; ++s) {
            if ((used_slots & (UINT32_C(1) << s)) == 0) {
                gslot = s;
                break;
            }
        }
        if (gslot == kMaxGuestSlots)
            return false;

        _busy = true;
        uint16_t irqs = 0;
        const bool ok = _ops.assign(_ctx, bdf, gslot, irqs);
        _busy = false;
        if (!ok)
            return false;

        d.state = dev_state::assigned;
        d.vm_id = vm_id;
        d.gslot = gslot;
        d.irqs = irqs;
        out = {bdf, gslot, irqs};
        return true;
    }

    bool devmgr::try_revoke(uint64_t vm_id, pt_grant &g) noexcept {
        if (_busy || !_ops.try_revoke || !vm_id)
            return false;
        size_t idx = kMaxDevs;
        for (size_t i = 0; i < _count; ++i) {
            if (_devs[i].state == dev_state::assigned && _devs[i].vm_id == vm_id && _devs[i].desc.bdf == g.bdf &&
                _devs[i].gslot == g.gslot) {
                idx = i;
                break;
            }
        }
        if (idx == kMaxDevs)
            return false;

        _busy = true;
        const free_rc rc = _ops.try_revoke(_ctx, g.bdf, g.gslot);
        _busy = false;

        g = {};
        if (rc == free_rc::ok) {
            _devs[idx].state = dev_state::available;
            _devs[idx].vm_id = 0;
            _devs[idx].gslot = 0;
            _devs[idx].irqs = 0;
            return true;
        }
        _devs[idx].state =
            (rc == free_rc::locked) ? dev_state::quarantine_locked : dev_state::quarantine_pending;
        return false;
    }

}  // namespace syle

extern "C" {

bool syle_pci_pt_is_nvme(uint32_t class_code) {
    return syle::devmgr::is_nvme(class_code);
}

bool syle_pci_pt_is_xhci(uint32_t class_code) {
    return syle::devmgr::is_xhci(class_code);
}

unsigned syle_pci_pt_scan_pass(uint32_t class_code, bool is_host_boot_controller) {
    return syle::devmgr::scan_pass(class_code, is_host_boot_controller);
}

enum syle_pci_pt_owner syle_pci_pt_classify_device(const struct syle_pci_pt_candidate *cand,
                                                   unsigned assigned_count, unsigned max_devs,
                                                   unsigned irqs_used, unsigned max_irqs) {
    return cand ? syle::pci_pt_classify_device(*cand, assigned_count, max_devs, irqs_used, max_irqs)
                : SYLE_PCI_OWNER_HOST_PLATFORM;
}

const char *syle_pci_pt_owner_reason(enum syle_pci_pt_owner owner) {
    return syle::pci_pt_owner_reason(owner);
}

unsigned syle_pci_pt_guest_slot(unsigned index) {
    return syle::pci_pt_guest_slot(index);
}

bool syle_pci_pt_is_boot_bdf(bool has_boot, uint8_t boot_bus, uint8_t boot_dev, uint8_t boot_fn, uint16_t bdf) {
    return syle::devmgr::is_boot_bdf(has_boot, boot_bus, boot_dev, boot_fn, bdf);
}

void syle_pci_pt_run_discovery_passes(const struct syle_pci_pt_inv_entry *entries, unsigned count,
                                      uint32_t skip_flags_mask,
                                      bool has_boot, uint8_t boot_bus, uint8_t boot_dev, uint8_t boot_fn,
                                      syle_pci_pt_discover_visit_fn visit, void *ctx) {
    syle::pci_pt_run_discovery_passes(entries, count, skip_flags_mask, has_boot, boot_bus, boot_dev, boot_fn, visit,
                                      ctx);
}

}  // extern "C"
