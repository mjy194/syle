#include "diagnostics.hpp"

namespace krnl::pci {
    namespace {
        constexpr uint32_t nvme_offsets[kNvmeObsCount] = {0, 4, 8, 0x14, 0x1c, 0x24, 0x28, 0x2c, 0x30, 0x34};
    }

    void observe_mmio(mmio_obs &obs, unsigned bar, uint64_t offset, unsigned width, bool write,
                      uint64_t value) noexcept {
        if (write)
            ++obs.mmio_writes;
        else
            ++obs.mmio_reads;
        obs.last_bar = bar;
        obs.last_offset = offset;
        obs.last_width = width;
        obs.last_write = write;
        obs.last_value = value;
        if (!obs.is_nvme || bar || (width != 4u && width != 8u))
            return;
        for (unsigned i = 0; i < kNvmeObsCount; ++i) {
            const uint32_t reg = nvme_offsets[i];
            // CC and queue configuration are writes; CAP/VS/CSTS are reads.
            if (reg < offset || reg - offset > width - 4u || write != (reg >= 0x14u && reg != 0x1cu))
                continue;
            obs.nvme_seen |= 1u << i;
            obs.nvme_values[i] = static_cast<uint32_t>(value >> ((reg - offset) * 8u));
        }
    }

    [[nodiscard]] const uint32_t *nvme_observed_offsets(unsigned *out_count) noexcept {
        if (out_count)
            *out_count = static_cast<unsigned>(kNvmeObsCount);
        return nvme_offsets;
    }

    void format_device_status(const status_snapshot &snap,
                              void (*log_text_fn)(const char *),
                              void (*log_hex_fn)(uint64_t)) noexcept {
        if (!log_text_fn || !log_hex_fn)
            return;
        log_text_fn("PCI_PT.STATUS slot="); log_hex_fn(snap.slot);
        log_text_fn(" delivered="); log_hex_fn(snap.delivered_irqs);
        log_text_fn(" vectors="); log_hex_fn(snap.irq_count); log_text_fn("\n");
        log_text_fn("PCI_PT.PROGRESS bdf="); log_hex_fn(snap.bdf);
        log_text_fn(" guest_command="); log_hex_fn(snap.guest_cmd);
        log_text_fn(" host_command_written="); log_hex_fn(snap.host_command);
        log_text_fn(" msi_enabled="); log_hex_fn(snap.guest_msi_en);
        log_text_fn(" msix_control="); log_hex_fn(snap.guest_msix_control);
        log_text_fn(" msix_valid_unmasked="); log_hex_fn(snap.msix_valid_unmasked);
        log_text_fn(" host_received="); log_hex_fn(snap.host_received);
        log_text_fn(" pending="); log_hex_fn(snap.pending);
        log_text_fn(" native_bar_mask="); log_hex_fn(snap.native_bar_mask);
        if (snap.obs) {
            log_text_fn(" trapped_reads="); log_hex_fn(snap.obs->mmio_reads);
            log_text_fn(" trapped_writes="); log_hex_fn(snap.obs->mmio_writes);
            log_text_fn(" last_bar="); log_hex_fn(snap.obs->last_bar);
            log_text_fn(" last_offset="); log_hex_fn(snap.obs->last_offset);
            log_text_fn(" last_width="); log_hex_fn(snap.obs->last_width);
            log_text_fn(" last_write="); log_hex_fn(snap.obs->last_write);
            log_text_fn(" last_value="); log_hex_fn(snap.obs->last_value);
            unsigned nvme_count = 0;
            const uint32_t *offsets = nvme_observed_offsets(&nvme_count);
            if (snap.obs->is_nvme) {
                for (unsigned j = 0; j < nvme_count; ++j) {
                    if (!(snap.obs->nvme_seen & (1u << j)))
                        continue;
                    log_text_fn("PCI_PT.NVME_OBSERVED bdf="); log_hex_fn(snap.bdf);
                    log_text_fn(" offset="); log_hex_fn(offsets[j]);
                    log_text_fn(" value="); log_hex_fn(snap.obs->nvme_values[j]);
                }
            }
        }
    }
}  // namespace krnl::pci
