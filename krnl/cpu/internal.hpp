#ifndef SYLE_KRNL_CPU_INTERNAL_HPP
#define SYLE_KRNL_CPU_INTERNAL_HPP

#include <cstdint>

#include "../../include/krnl/cpu.hpp"
#include "../../include/krnl/ptr.hpp"
#include "../../include/syle/boot.h"

#ifndef HOST_AP_LIMIT
#if defined(SYLE_HOST_CPU_COUNT)
#if SYLE_HOST_CPU_COUNT < 2 || SYLE_HOST_CPU_COUNT > 128
#error "SYLE_HOST_CPU_COUNT must include the BSP and 1 to 127 APs"
#endif
#define HOST_AP_LIMIT (SYLE_HOST_CPU_COUNT-1u)
#else
#define HOST_AP_LIMIT 127u
#endif
#endif

extern "C" volatile uint64_t *smp_cpu_vmx_fault_slot(void);

namespace krnl::cpu {

    enum class topology_result : uint8_t {
        ok,
        apic_mode,
        acpi,
    };

    struct topology final {
        uint64_t lapic_base{};
        uint32_t bsp_id{};
        uint32_t ap_ids[HOST_AP_LIMIT]{};
        unsigned enabled_count{};
        bool x2apic{};
    };

    struct apic final {
        krnl::ptr<volatile uint32_t> registers{};
        bool x2apic{};

        [[nodiscard]] explicit operator bool() const noexcept {
            return x2apic || static_cast<bool>(registers);
        }
    };

    struct ap_fault final {
        uint64_t vector{}, error{}, rip{}, cr2{};
    };

    enum class ap_start_result : uint8_t { started, invalid, send_failed, wait_failed };
    enum class wake_mode : uint8_t { poll, ipi };
    enum class call_result : uint8_t { done, parked, invalid, busy, pending, send_failed, fault };
    using ap_callback = void (*)(void *) noexcept;
    using bsp_callback = bool (*)(uint64_t) noexcept;

    struct ap_ref final {
        uint16_t slot{UINT16_MAX};

        [[nodiscard]] explicit operator bool() const noexcept {
            return slot != UINT16_MAX;
        }
    };

    // Single-submitter ticket for a polling worker. The callback and its context
    // remain resident through a timeout. A ticket itself is never read by the AP.
    class worker_call final {
        public:
            static constexpr unsigned receipt_capacity = 128;
            constexpr worker_call() noexcept = default;
            worker_call(const worker_call &) = delete;
            worker_call &operator=(const worker_call &) = delete;
            [[nodiscard]] bool reserve(ap_ref, bool (*)(void *) noexcept, void *, uint64_t id = 0) noexcept;
            void submit() noexcept;
            [[nodiscard]] bool join(unsigned spins, bool &result) noexcept;
            void release() noexcept;

        private:
            ap_ref _target{};
    };

    // Internal SMP / APIC / SIPI free functions sealed inside krnl/cpu/.
    [[nodiscard]] topology_result discover_topology(const syle_boot_info &boot, topology &out) noexcept;
    [[nodiscard]] apic bind_apic(uint64_t physical, bool x2apic) noexcept;
    [[nodiscard]] uint64_t apic_base() noexcept;
    [[nodiscard]] uint32_t boot_id(bool x2apic) noexcept;
    [[nodiscard]] uint32_t apic_id(const apic &) noexcept;
    void apic_eoi(const apic &) noexcept;
    bool apic_init_local(const apic &) noexcept;
    bool apic_send(const apic &, uint32_t target, uint32_t command) noexcept;
    [[nodiscard]] uint32_t current_id() noexcept;
    bool prepare_aps(const syle_boot_info &, const topology &, void (*)(void *), void *const *, unsigned,
                     ap_ref *out) noexcept;
    [[nodiscard]] ap_start_result start_ap(ap_ref, const apic &) noexcept;
    [[nodiscard]] bool prepare_workers(const syle_boot_info &, const topology &, wake_mode, unsigned count,
                                       ap_ref *out, bsp_callback handler = nullptr) noexcept;
    [[nodiscard]] bool request_bsp(uint64_t value, unsigned spins) noexcept;
    [[nodiscard]] bool bsp_work_quarantined() noexcept;
    [[nodiscard]] uint64_t bsp_work_quarantined_token() noexcept;
    [[nodiscard]] bool collect_bsp_retired(uint64_t id, bool *out_result = nullptr) noexcept;
    [[nodiscard]] uint64_t next_call_token(ap_ref) noexcept;
    [[nodiscard]] bool worker_quarantined(ap_ref) noexcept;
    [[nodiscard]] call_result call_ap(ap_ref, ap_callback, void *, unsigned spins) noexcept;
    [[nodiscard]] call_result wait_ap(ap_ref, unsigned spins) noexcept;
    [[nodiscard]] call_result park_ap(ap_ref, unsigned spins) noexcept;
    [[nodiscard]] bool collect_retired(ap_ref, uint64_t id, bool *out_result = nullptr) noexcept;
    [[nodiscard]] bool drain_worker(ap_ref, unsigned spins) noexcept;
    [[nodiscard]] uint64_t ap_stack_top(ap_ref) noexcept;
    [[nodiscard]] bool ap_online(ap_ref) noexcept;
    [[nodiscard]] bool read_ap_fault(ap_ref, ap_fault &) noexcept;
    void publish_online(ap_ref) noexcept;
    void set_ipi_handler(void (*)(void *), void *) noexcept;
    void set_bsp_ipi_handler(void (*)(void *), void *) noexcept;
    void set_bsp_local_apic(const apic &) noexcept;

    // Dedicated IPI vector for cross-core TLB shootdown (0x40 is AP worker wake).
    inline constexpr uint8_t kTlbShootdownVector = 0x41u;

    // Register runtime core table after SMP bringup so public krnl::cpu::core works.
    // discovered defaults to total (online); when discovered > total, cur() can still
    // resolve offline/discovered logical indices while cnt() reports online count.
    void register_cores(uint32_t total, const uint32_t *apic_ids, const ap_ref *ap_handles,
                        const apic &bsp_apic, uint32_t discovered = 0u) noexcept;
    [[nodiscard]] bool dispatch_bsp_handler(uint64_t val) noexcept;
    [[nodiscard]] bool tlb_shootdown(uint64_t va, size_t pages, uint32_t spins = 0u) noexcept;
    void handle_tlb_shootdown_ipi() noexcept;

}  // namespace krnl::cpu

#endif /* SYLE_KRNL_CPU_INTERNAL_HPP */
