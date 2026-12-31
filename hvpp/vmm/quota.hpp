#ifndef SYLE_VMM_QUOTA_HPP
#define SYLE_VMM_QUOTA_HPP

#include <stddef.h>
#include <stdint.h>

#include <hv/domain.hpp>
#include <hv/hv.hpp>

namespace vmm {

    enum class free_rc : uint8_t {
        ok = 0,
        retry = 1,
        locked = 2,
    };

    struct mem_grant {
        uint64_t id{};
        syle::hv_phys_ext ext{};
    };

    struct q_stats {
        uint32_t pending{};
        uint32_t locked{};
        uint64_t locked_bytes{};
    };

    struct mem_backend_ops {
        bool (*alloc)(void *ctx, uint64_t vm_id, uint64_t sz, uint32_t flags, syle::hv_phys_ext &out) noexcept {};
        free_rc (*try_free)(void *ctx, uint64_t vm_id, const syle::hv_phys_ext &ext) noexcept {};
    };

    // VMM 内部内存配额、跨 VM 共享窗口授权与销毁隔离账本引擎（轻量替代 memmgr）。
    // 不复制物理页分配器或页表实现，物理页生命周期由外部注入的 mem_backend_ops 承担。
    class quota final {
        public:
            static constexpr size_t kMaxGrants = 64;
            static constexpr size_t kMaxVmBudgets = 16;
            static constexpr uint64_t kPageSize = 4096u;

            constexpr quota() noexcept = default;
            ~quota() noexcept {
                if (_busy || active_count(0) != 0u || has_retained(0))
                    __builtin_trap();
                for (const auto &s : _spaces)
                    if (s.epoch != 0u)
                        __builtin_trap();
                for (const auto &w : _windows)
                    if (w.grant != nullptr)
                        __builtin_trap();
            }
            quota(const quota &) = delete;
            quota &operator=(const quota &) = delete;
            quota(quota &&) = delete;
            quota &operator=(quota &&) = delete;

            [[nodiscard]] bool bind_backend(const mem_backend_ops &ops, void *ctx) noexcept;

            // 全局与单 VM 内存预算配额管理（limit_bytes == 0 表示不设上限）。
            [[nodiscard]] bool set_global_budget(uint64_t limit_bytes) noexcept;
            [[nodiscard]] bool set_vm_budget(uint64_t vm_id, uint64_t limit_bytes) noexcept;
            [[nodiscard]] uint64_t global_budget() const noexcept { return _global_budget; }
            [[nodiscard]] uint64_t vm_budget_limit(uint64_t vm_id) const noexcept;
            [[nodiscard]] uint64_t active_bytes(uint64_t vm_id = 0) const noexcept;
            [[nodiscard]] uint64_t retained_bytes(uint64_t vm_id = 0) const noexcept;
            [[nodiscard]] uint64_t used_bytes(uint64_t vm_id = 0) const noexcept {
                return active_bytes(vm_id) + retained_bytes(vm_id);
            }
            [[nodiscard]] bool can_allocate(uint64_t vm_id, uint64_t sz) const noexcept;

            [[nodiscard]] bool alloc(uint64_t vm_id, uint64_t sz, uint32_t flags, mem_grant &out) noexcept;
            [[nodiscard]] bool try_free(uint64_t vm_id, mem_grant &g) noexcept;

            // 跨 VM 共享窗口授权策略：映射变更由控制面串行化，授权页保持驻留直至空间释放。
            [[nodiscard]] syle::domain::mapping_policy policy(uint64_t vm_id) noexcept;
            [[nodiscard]] uint64_t open_space(uint64_t owner) noexcept { return bind_space(this, owner); }
            void close_space(uint64_t epoch) noexcept { release_space(this, epoch); }
            [[nodiscard]] bool window_allows(uint64_t epoch, uint64_t gpa, uint64_t hpa, uint64_t size,
                                             uint8_t perm, uint8_t cache) const noexcept {
                return allows_const(this, epoch, gpa, hpa, size, perm, cache);
            }
            [[nodiscard]] bool authorize(uint64_t owner, const mem_grant &, uint64_t gpa,
                                         uint8_t permissions, uint8_t cache) noexcept;
            [[nodiscard]] bool revoke_window(uint64_t owner, const mem_grant &, uint64_t gpa) noexcept;
            [[nodiscard]] bool share(uint64_t owner, const mem_grant &, uint64_t recipient,
                                     uint64_t gpa, uint8_t permissions) noexcept;

            // 重试释放指定 vm_id（或 vm_id == 0 时全部 VM）的 quarantine_pending 隔离账目。
            // 仅当目标范围内既无 pending 也无 locked 隔离账目时返回 true。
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
                        const free_rc rc = _ops.try_free(_ctx, s.vm_id, s.ext);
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
                syle::hv_phys_ext ext{};
            };

            struct vm_budget_entry {
                uint64_t vm_id{};
                uint64_t limit_bytes{};
            };

            struct space {
                uint64_t owner{};
                uint64_t epoch{};
            };

            struct window {
                const grant_slot *grant{};
                uint64_t epoch{};
                uint64_t gpa{};
                uint8_t permissions{};
                uint8_t cache{};
            };

            [[nodiscard]] bool issue(uint64_t owner, const mem_grant &, uint64_t recipient,
                                     uint64_t gpa, uint8_t permissions, uint8_t cache) noexcept;
            [[nodiscard]] static uint64_t bind_space(void *, uint64_t) noexcept;
            static void release_space(void *, uint64_t) noexcept;
            [[nodiscard]] static bool allows_const(const quota *, uint64_t, uint64_t, uint64_t, uint64_t,
                                                   uint8_t, uint8_t) noexcept;
            [[nodiscard]] static bool allows(void *, uint64_t, uint64_t, uint64_t, uint64_t,
                                             uint8_t, uint8_t) noexcept;

            uint64_t _next_epoch{1};
            space _spaces[kMaxGrants]{};
            window _windows[2 * kMaxGrants]{};
            uint64_t _global_budget{};
            vm_budget_entry _vm_budgets[kMaxVmBudgets]{};

            mem_backend_ops _ops{};
            void *_ctx{};
            uint64_t _next_id{1};
            bool _busy{};
            grant_slot _slots[kMaxGrants]{};
    };

}  // namespace vmm

#endif /* SYLE_VMM_QUOTA_HPP */
