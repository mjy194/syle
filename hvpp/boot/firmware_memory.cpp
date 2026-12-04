#include "firmware_memory.hpp"

extern "C" {
    #include "../../hv/firmware_memory.h"
}

namespace {
    bool record_empty(const firmware_memory &memory) noexcept {
        if (memory.address_space.context || memory.address_space.map_bar || memory.address_space.unmap_bar ||
            memory.address_space.update_types)
            return false;
        if (memory.paging_policy || memory.startup_paging_policy || memory.prepared || memory.quarantined ||
            memory.eptp || memory.rejected_token || memory.mmio_pd_page || memory.mmio_pt_count || memory.flash_pages ||
            memory.physical_bits || memory.owner.context || memory.owner.allocate || memory.owner.release ||
            memory.owner.map || memory.owner.writeback)
            return false;
        for (unsigned i = 0; i < FWM_RAM_PAGES; ++i)
            if (memory.ram[i])
                return false;
        for (unsigned i = 0; i < FWM_FLASH_PAGES; ++i)
            if (memory.flash[i])
                return false;
        for (unsigned i = 0; i < FWM_TABLE_PAGES; ++i)
            if (memory.tables[i])
                return false;
        for (unsigned i = 0; i < FWM_HASH_SLOTS; ++i)
            if (memory.owned_hash[i])
                return false;
        for (unsigned i = 0; i < FWM_MMIO_HIGH_PDS; ++i)
            if (memory.mmio_high_pd_pages[i])
                return false;
        for (unsigned i = 0; i < FWM_MAX_MMIO_BARS; ++i)
            if (memory.mmio_pt_pages[i] || memory.mmio_bars[i].size)
                return false;
        return true;
    }

}  // namespace

namespace syle::boot {
    firmware_memory_owner::firmware_memory_owner(firmware_memory &record, const fwm_cpp_lifecycle_ops &ops) noexcept
        : _record(record),
          _ops(ops),
          _coord({this, ops.context,
                  [](void *ctx) {
                      auto &self = *static_cast<firmware_memory_owner *>(ctx);
                      return self._ops.can_release(self._ops.context, &self._record);
                  },
                  [](void *ctx) {
                      auto &self = *static_cast<firmware_memory_owner *>(ctx);
                      return self._ops.can_retain(self._ops.context, &self._record);
                  }}),
          _physical({&record,
                     [](void *ctx) {
                         return record_empty(*static_cast<firmware_memory *>(ctx));
                     },
                     [](void *ctx) {
                         return static_cast<firmware_memory *>(ctx)->prepared;
                     },
                     [](void *ctx) {
                         return static_cast<firmware_memory *>(ctx)->quarantined;
                     },
                     [](void *ctx) {
                         return fwm_release(static_cast<firmware_memory *>(ctx));
                     }},
                    _coord) {}

    bool firmware_memory_owner::accepts(const firmware_memory &record) noexcept {
        return record_empty(record);
    }

    bool firmware_memory_owner::matches(const fwm_cpp_lifecycle_ops &ops) const noexcept {
        return _ops.context == ops.context && _ops.can_release == ops.can_release &&
               _ops.can_retain == ops.can_retain && _ops.quiescent == ops.quiescent &&
               _ops.invalidate == ops.invalidate;
    }

    bool firmware_memory_owner::open(const sg_memory_ops &ops, const void *code, size_t code_size, const void *vars,
                                     size_t vars_size, unsigned bits) noexcept {
        struct request {
                firmware_memory *record;
                const sg_memory_ops *ops;
                const void *code;
                size_t code_size;
                const void *vars;
                size_t vars_size;
                unsigned bits;
        };

        request req{&_record, &ops, code, code_size, vars, vars_size, bits};
        return _physical.open(
            [](void *ctx) {
                auto &r = *static_cast<request *>(ctx);
                return fwm_prepare_backing(r.record, r.ops, r.code, r.code_size, r.vars, r.vars_size, r.bits);
            },
            &req);
    }

    bool firmware_memory_owner::warm_reset(const uint8_t *code, size_t bytes) noexcept {
#ifdef SYLE_WINDOWS_GUEST
            struct request {
                    firmware_memory *record;
                    const uint8_t *code;
                    size_t bytes;
            } req{&_record, code, bytes};

            return _physical.reinitialize(
                [](void *ctx) {
                    auto &r = *static_cast<request *>(ctx);
                    return fwm_warm_reset(r.record, r.code, r.bytes);
                },
                &req);
#else
            (void)code;
            (void)bytes;
            return false;
#endif

    }

    fwm_cpp_info firmware_memory_owner::query() const noexcept {
        const auto status = _physical.query();
        fwm_cpp_phase phase = fwm_cpp_failed;
        switch (status.phase) {
            case memory_phase::empty:
                phase = fwm_cpp_empty;
                break;
            case memory_phase::opening:
                phase = fwm_cpp_opening;
                break;
            case memory_phase::ready:
                phase = fwm_cpp_ready;
                break;
            case memory_phase::published:
                phase = fwm_cpp_published;
                break;
            case memory_phase::retained:
                phase = fwm_cpp_retained;
                break;
            case memory_phase::closing:
                phase = fwm_cpp_closing;
                break;
            case memory_phase::closed:
                phase = fwm_cpp_closed;
                break;
            case memory_phase::failed:
                phase = fwm_cpp_failed;
                break;
            case memory_phase::quarantined:
                phase = fwm_cpp_quarantined;
                break;
        }
        return {phase, status.generation, status.published, status.provider, status.machine};
    }
}  // namespace syle::boot
