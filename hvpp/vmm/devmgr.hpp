#ifndef SYLE_VMM_DEVMGR_HPP
#define SYLE_VMM_DEVMGR_HPP

#include <stddef.h>
#include <stdint.h>

#include "memmgr.hpp"

namespace syle {

    struct dev_desc {
            static constexpr uint32_t kFlagBoot = UINT32_C(1) << 0;
            static constexpr uint32_t kFlagMsi = UINT32_C(1) << 1;
            static constexpr uint32_t kFlagDma = UINT32_C(1) << 2;
            static constexpr uint32_t kFlagHostReserved = UINT32_C(1) << 3;

            uint16_t bdf{};
            uint8_t hdr_type{};
            uint32_t cls{};
            uint32_t flags{};
    };

    struct pt_grant {
            uint16_t bdf{};
            uint8_t gslot{};
            uint16_t irqs{};
    };

    struct dev_backend_ops {
            bool (*assign)(void *ctx, uint16_t bdf, uint8_t gslot, uint16_t &irqs_out) noexcept {};
            free_rc (*try_revoke)(void *ctx, uint16_t bdf, uint8_t gslot) noexcept {};
    };

    /* Host physical device inventory & passthrough assignment manager owned by VMM.
     * Enforces internal admission policy (blocks host_reserved/boot devices),
     * fail-closed revocation quarantine, and explicit reap() retry. */
    class devmgr final {
        public:
            static constexpr size_t kMaxDevs = 32;
            static constexpr uint8_t kMaxGuestSlots = 16;

            constexpr devmgr() noexcept = default;
            devmgr(const devmgr &) = delete;
            devmgr &operator=(const devmgr &) = delete;
            devmgr(devmgr &&) = delete;
            devmgr &operator=(devmgr &&) = delete;

            [[nodiscard]] bool bind_backend(const dev_backend_ops &ops, void *ctx) noexcept;

            /* Atomically register host PCI devices (rejects duplicates or overflow without mutating). */
            [[nodiscard]] bool reg(const dev_desc *devs, unsigned cnt) noexcept;

            [[nodiscard]] bool assign(uint64_t vm_id, uint16_t bdf, pt_grant &out) noexcept;
            [[nodiscard]] bool try_revoke(uint64_t vm_id, pt_grant &g) noexcept;

            /* Retry revoking all quarantine_pending devices for vm_id (or all VMs if vm_id == 0).
             * Returns true iff zero pending and zero locked devices remain for that scope. */
            [[nodiscard]] bool reap(uint64_t vm_id) noexcept {
                if (_busy || !_ops.try_revoke)
                    return !has_retained(vm_id);
                _busy = true;
                bool clean = true;
                for (size_t i = 0; i < _count; ++i) {
                    auto &d = _devs[i];
                    if (vm_id != 0 && d.vm_id != vm_id)
                        continue;
                    if (d.state == dev_state::quarantine_pending) {
                        const free_rc rc = _ops.try_revoke(_ctx, d.desc.bdf, d.gslot);
                        if (rc == free_rc::ok) {
                            d.state = dev_state::available;
                            d.vm_id = 0;
                            d.gslot = 0;
                            d.irqs = 0;
                        } else if (rc == free_rc::locked) {
                            d.state = dev_state::quarantine_locked;
                            clean = false;
                        } else {
                            clean = false;
                        }
                    } else if (d.state == dev_state::quarantine_locked) {
                        clean = false;
                    }
                }
                _busy = false;
                return clean;
            }

            [[nodiscard]] q_stats stats(uint64_t vm_id = 0) const noexcept {
                q_stats st{};
                for (size_t i = 0; i < _count; ++i) {
                    const auto &d = _devs[i];
                    if (vm_id != 0 && d.vm_id != vm_id)
                        continue;
                    if (d.state == dev_state::quarantine_pending)
                        ++st.pending;
                    else if (d.state == dev_state::quarantine_locked)
                        ++st.locked;
                }
                return st;
            }

            [[nodiscard]] size_t registered_count() const noexcept {
                return _count;
            }

            [[nodiscard]] size_t assigned_count(uint64_t vm_id = 0) const noexcept {
                size_t n = 0;
                for (size_t i = 0; i < _count; ++i) {
                    if (_devs[i].state == dev_state::assigned && (vm_id == 0 || _devs[i].vm_id == vm_id))
                        ++n;
                }
                return n;
            }

            [[nodiscard]] bool has_retained(uint64_t vm_id = 0) const noexcept {
                for (size_t i = 0; i < _count; ++i) {
                    const auto &d = _devs[i];
                    if (vm_id != 0 && d.vm_id != vm_id)
                        continue;
                    if (d.state == dev_state::quarantine_pending || d.state == dev_state::quarantine_locked)
                        return true;
                }
                return false;
            }

        private:
            enum class dev_state : uint8_t {
                available = 0,
                assigned = 1,
                quarantine_pending = 2,
                quarantine_locked = 3,
            };

            struct dev_slot {
                    dev_desc desc{};
                    dev_state state{dev_state::available};
                    uint64_t vm_id{};
                    uint8_t gslot{};
                    uint16_t irqs{};
            };

            dev_backend_ops _ops{};
            void *_ctx{};
            size_t _count{};
            bool _busy{};
            dev_slot _devs[kMaxDevs]{};
    };

}  // namespace syle

#endif /* SYLE_VMM_DEVMGR_HPP */
