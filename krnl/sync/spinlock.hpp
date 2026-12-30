#ifndef SYLE_KRNL_SYNC_SPINLOCK_HPP
#define SYLE_KRNL_SYNC_SPINLOCK_HPP

#include <cstdint>

#if defined(SYLE_KERNEL) && (!defined(__STDC_HOSTED__) || (__STDC_HOSTED__ == 0))
#define SYLE_KRNL_BAREMETAL 1
#else
#define SYLE_KRNL_BAREMETAL 0
#endif

namespace krnl::sync {

    // Fixed acyclic lock hierarchy for krnl subsystems:
    //   vtd (1) -> pci_cfg (2) -> pgt (3) -> pmm (4) -> cpu_irq (5) -> diag (6)
    // Lower-ranked locks may only acquire higher-ranked locks.
    enum class lock_rank : uint8_t {
        vtd = 1u,
        pci_cfg = 2u,
        pgt = 3u,
        pmm = 4u,
        cpu_irq = 5u,
        diag = 6u,
    };

    inline void cpu_relax() noexcept {
#if defined(__x86_64__) || defined(__i386__)
        __asm__ volatile("pause" : : : "memory");
#else
        __atomic_signal_fence(__ATOMIC_SEQ_CST);
#endif
    }

    [[nodiscard]] inline uint64_t irq_save_disable() noexcept {
#if SYLE_KRNL_BAREMETAL
        uint64_t rflags = 0u;
        __asm__ volatile("pushfq; popq %0; cli" : "=r"(rflags) : : "memory");
        return rflags;
#else
        return 0u;
#endif
    }

    inline void irq_restore(uint64_t rflags) noexcept {
#if SYLE_KRNL_BAREMETAL
        if (rflags & (UINT64_C(1) << 9u))
            __asm__ volatile("sti" : : : "memory");
#else
        (void)rflags;
#endif
    }

#if !SYLE_KRNL_BAREMETAL
    namespace detail {
        inline thread_local uint8_t t_held_ranks = 0u;

        inline void check_acquire_rank(lock_rank r) noexcept {
            const uint8_t bit = static_cast<uint8_t>(1u << static_cast<unsigned>(r));
            const uint8_t ge_mask = static_cast<uint8_t>(~(bit - 1u));
            if ((t_held_ranks & ge_mask) != 0u)
                __builtin_trap();
            t_held_ranks = static_cast<uint8_t>(t_held_ranks | bit);
        }

        inline void check_release_rank(lock_rank r) noexcept {
            const uint8_t bit = static_cast<uint8_t>(1u << static_cast<unsigned>(r));
            if ((t_held_ranks & bit) == 0u)
                __builtin_trap();
            t_held_ranks = static_cast<uint8_t>(t_held_ranks & ~bit);
        }
    }  // namespace detail
#endif

    // Zero-initialized (.bss) IRQ-disabling TTAS spinlock with static rank.
    template <lock_rank Rank>
    class irq_spinlock final {
        public:
            static constexpr lock_rank rank = Rank;

            constexpr irq_spinlock() noexcept = default;
            irq_spinlock(const irq_spinlock &) = delete;
            irq_spinlock &operator=(const irq_spinlock &) = delete;

            [[nodiscard]] uint64_t lock() noexcept {
                const uint64_t flags = irq_save_disable();
#if !SYLE_KRNL_BAREMETAL
                detail::check_acquire_rank(Rank);
#endif
                for (;;) {
                    if (__atomic_exchange_n(&_locked, 1u, __ATOMIC_ACQUIRE) == 0u)
                        break;
                    while (__atomic_load_n(&_locked, __ATOMIC_RELAXED) != 0u)
                        cpu_relax();
                }
                return flags;
            }

            [[nodiscard]] bool try_lock(uint64_t &flags_out) noexcept {
                const uint64_t flags = irq_save_disable();
                if (__atomic_exchange_n(&_locked, 1u, __ATOMIC_ACQUIRE) == 0u) {
#if !SYLE_KRNL_BAREMETAL
                    detail::check_acquire_rank(Rank);
#endif
                    flags_out = flags;
                    return true;
                }
                irq_restore(flags);
                return false;
            }

            void unlock(uint64_t flags) noexcept {
#if !SYLE_KRNL_BAREMETAL
                detail::check_release_rank(Rank);
#endif
                __atomic_store_n(&_locked, 0u, __ATOMIC_RELEASE);
                irq_restore(flags);
            }

            [[nodiscard]] bool is_locked() const noexcept {
                return __atomic_load_n(&_locked, __ATOMIC_RELAXED) != 0u;
            }

        private:
            uint32_t _locked{};
    };

    template <typename Lock>
    class irq_lock_guard final {
        public:
            explicit irq_lock_guard(Lock &l) noexcept : _lock(&l), _flags(l.lock()) {}
            ~irq_lock_guard() noexcept { unlock(); }

            irq_lock_guard(const irq_lock_guard &) = delete;
            irq_lock_guard &operator=(const irq_lock_guard &) = delete;

            void unlock() noexcept {
                if (_lock) {
                    _lock->unlock(_flags);
                    _lock = nullptr;
                }
            }

        private:
            Lock *_lock{};
            uint64_t _flags{};
    };

}  // namespace krnl::sync

#endif /* SYLE_KRNL_SYNC_SPINLOCK_HPP */
