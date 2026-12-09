#ifndef SYLE_VMM_MEMMGR_HPP
#define SYLE_VMM_MEMMGR_HPP

#include <stddef.h>
#include <stdint.h>

#include "../hv/hv.hpp"

namespace syle {

    enum class free_rc : uint8_t {
        ok = 0,
        retry = 1,
        locked = 2,
    };

    struct mem_grant {
            uint64_t id{};
            hv::phys_ext ext{};
    };

    struct q_stats {
            uint32_t pending{};
            uint32_t locked{};
            uint64_t locked_bytes{};
    };

    struct mem_backend_ops {
            bool (*alloc)(void *ctx, uint64_t sz, uint32_t flags, hv::phys_ext &out) noexcept {};
            free_rc (*try_free)(void *ctx, const hv::phys_ext &ext) noexcept {};
    };

    /* Host physical page/extent allocator owned by VMM.
     * Enforces zero-heap, fail-closed quarantine, and explicit reap() retry. */
    class memmgr final {
        public:
            static constexpr size_t kMaxGrants = 64;
            static constexpr uint64_t kPageSize = 4096u;

            constexpr memmgr() noexcept = default;
            memmgr(const memmgr &) = delete;
            memmgr &operator=(const memmgr &) = delete;
            memmgr(memmgr &&) = delete;
            memmgr &operator=(memmgr &&) = delete;

            [[nodiscard]] bool bind_backend(const mem_backend_ops &ops, void *ctx) noexcept;

            [[nodiscard]] bool alloc(uint64_t vm_id, uint64_t sz, uint32_t flags, mem_grant &out) noexcept;
            [[nodiscard]] bool try_free(uint64_t vm_id, mem_grant &g) noexcept;

            /* Retry freeing all quarantine_pending grants for vm_id (or all VMs if vm_id == 0).
             * Returns true iff zero pending and zero locked grants remain for that scope. */
            [[nodiscard]] bool reap(uint64_t vm_id) noexcept {
                if (_busy || !_ops.try_free)
                    return !has_retained(vm_id);
                _busy = true;
                bool clean = true;
                for (size_t i = 0; i < kMaxGrants; ++i) {
                    auto &s = _slots[i];
                    if (s.state == slot_state::empty)
                        continue;
                    if (vm_id != 0 && s.vm_id != vm_id)
                        continue;
                    if (s.state == slot_state::quarantine_pending) {
                        const free_rc rc = _ops.try_free(_ctx, s.ext);
                        if (rc == free_rc::ok) {
                            s = {};
                        } else if (rc == free_rc::locked) {
                            s.state = slot_state::quarantine_locked;
                            clean = false;
                        } else {
                            clean = false;
                        }
                    } else if (s.state == slot_state::quarantine_locked) {
                        clean = false;
                    }
                }
                _busy = false;
                return clean;
            }

            [[nodiscard]] q_stats stats(uint64_t vm_id = 0) const noexcept {
                q_stats st{};
                for (size_t i = 0; i < kMaxGrants; ++i) {
                    const auto &s = _slots[i];
                    if (s.state == slot_state::empty)
                        continue;
                    if (vm_id != 0 && s.vm_id != vm_id)
                        continue;
                    if (s.state == slot_state::quarantine_pending) {
                        ++st.pending;
                    } else if (s.state == slot_state::quarantine_locked) {
                        ++st.locked;
                        st.locked_bytes += s.ext.size;
                    }
                }
                return st;
            }

            [[nodiscard]] size_t active_count(uint64_t vm_id = 0) const noexcept {
                size_t n = 0;
                for (size_t i = 0; i < kMaxGrants; ++i) {
                    const auto &s = _slots[i];
                    if (s.state == slot_state::active && (vm_id == 0 || s.vm_id == vm_id))
                        ++n;
                }
                return n;
            }

            [[nodiscard]] bool has_retained(uint64_t vm_id = 0) const noexcept {
                for (size_t i = 0; i < kMaxGrants; ++i) {
                    const auto &s = _slots[i];
                    if (s.state == slot_state::empty)
                        continue;
                    if (vm_id != 0 && s.vm_id != vm_id)
                        continue;
                    if (s.state == slot_state::quarantine_pending || s.state == slot_state::quarantine_locked)
                        return true;
                }
                return false;
            }

        private:
            enum class slot_state : uint8_t {
                empty = 0,
                active = 1,
                quarantine_pending = 2,
                quarantine_locked = 3,
            };

            struct grant_slot {
                    slot_state state{slot_state::empty};
                    uint64_t vm_id{};
                    uint64_t id{};
                    hv::phys_ext ext{};
            };

            mem_backend_ops _ops{};
            void *_ctx{};
            uint64_t _next_id{1};
            bool _busy{};
            grant_slot _slots[kMaxGrants]{};
    };

}  // namespace syle

#endif /* SYLE_VMM_MEMMGR_HPP */
