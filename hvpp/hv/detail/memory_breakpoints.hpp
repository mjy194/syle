#pragma once

#include <hv/hv_types.hpp>
#include "../mmu.hpp"
#include "../../support/aperture_gate.hpp"

namespace syle::detail {

    // HVM-owned set of already-unmapped GPA apertures. Shared access spans
    // both Stage-2 edits and vCPU entry/exit; install/revoke are exclusive.
    class memory_breakpoints final {
        public:
            static constexpr uint64_t kPage = 4096u;
            static constexpr uint64_t kLimit = UINT64_C(1) << 48;
            static constexpr uint64_t kMaxSize = kPage * 64u;
            static constexpr unsigned kCapacity = 16u;

            [[nodiscard]] static bool valid_range(uint64_t gpa, uint64_t size) noexcept {
                return size && size <= kMaxSize && !(gpa & (kPage - 1u)) &&
                       !(size & (kPage - 1u)) && gpa < kLimit && size <= kLimit - gpa;
            }

            [[nodiscard]] aperture_gate &gate() const noexcept { return _gate; }

            // The caller pins the range set, and its own range cannot wrap.
            [[nodiscard]] bool overlaps(uint64_t gpa, uint64_t size) const noexcept {
                for (const auto &r : _ranges)
                    if (r.id && gpa < r.gpa + r.size && r.gpa < gpa + size)
                        return true;
                return false;
            }

            // Called only with the exclusive gate and a live, published MMU.
            [[nodiscard]] hv_status arm(const hv_mmu &mmu, uint64_t gpa, uint64_t size, uint64_t &id) noexcept {
                if (overlaps(gpa, size))
                    return hv_status::invalid_arg;
                if (_last_id == UINT64_MAX)
                    return hv_status::invalid_state;
                range *free = nullptr;
                for (auto &r : _ranges)
                    if (!r.id) {
                        free = &r;
                        break;
                    }
                if (!free)
                    return hv_status::no_memory;
                for (uint64_t off = 0; off < size; off += kPage) {
                    hv_mmu_map mapping{};
                    const auto rc = mmu.xlate(gpa + off, mapping);
                    if (rc != hv_mmu_rc::miss)
                        return rc == hv_mmu_rc::ok ? hv_status::invalid_arg : hv_status::hw_fault;
                }
                id = ++_last_id;
                *free = {gpa, size, id};
                return hv_status::ok;
            }

            [[nodiscard]] hv_status clear(uint64_t id) noexcept {
                if (!id)
                    return hv_status::invalid_arg;
                for (auto &r : _ranges)
                    if (r.id == id) {
                        r = {};
                        return hv_status::ok;
                    }
                return hv_status::invalid_arg;
            }

            void clear_all() noexcept {
                for (auto &r : _ranges)
                    r = {};
                // Do not reuse old IDs when the owner rebinds the MMU view.
            }

            // Raw exit bits are not a decoded access. Only the already
            // verified final-data observation is accepted as a typed hit.
            [[nodiscard]] hv_status observe(hv_exit &ex) const noexcept {
                if (ex.reason != exit_reason::ept_npt_violation)
                    return hv_status::ok;
                for (const auto &r : _ranges) {
                    if (!r.id)
                        continue;
                    // With any watch active, an unknown GPA cannot prove
                    // non-membership. Do not hand it to legacy dispatch.
                    if (!(ex.valid_fields & kHvExitValidGuestPhys))
                        return hv_status::hw_fault;
                    if (ex.guest_phys < r.gpa || ex.guest_phys - r.gpa >= r.size)
                        continue;
                    const auto data = ex.translated_data();
                    if (data.kind != hv_translated_data_kind::read && data.kind != hv_translated_data_kind::write)
                        return hv_status::hw_fault; // Never dispatch an ambiguous hit as legacy MMIO.
                    ex.memory_breakpoint = {r.id, data.guest_phys, data.kind};
                    ex.reason = exit_reason::memory_breakpoint;
                    break;
                }
                return hv_status::ok;
            }

        private:
            struct range {
                    uint64_t gpa{}, size{}, id{};
            };
            mutable aperture_gate _gate{};
            range _ranges[kCapacity]{};
            uint64_t _last_id{};
    };

}  // namespace syle::detail
