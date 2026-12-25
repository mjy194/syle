#ifndef SYLE_KRNL_CPU_HPP
#define SYLE_KRNL_CPU_HPP

#include <cstdint>

#include "../syle/boot.h"
#include "../syle/host_cpu.h"
#include "page.hpp"
#include "ptr.hpp"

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

    struct ap_ref final {
            uint16_t slot{UINT16_MAX};

            [[nodiscard]] explicit operator bool() const noexcept {
                return slot != UINT16_MAX;
            }
    };

    struct svc final {
            [[nodiscard]] topology_result discover_topology(const syle_boot_info &boot, topology &out) const noexcept;
            [[nodiscard]] apic bind_apic(uint64_t physical, bool x2apic) const noexcept;
            [[nodiscard]] uint64_t apic_base() const noexcept;
            [[nodiscard]] uint32_t boot_id(bool x2apic) const noexcept;
            [[nodiscard]] uint32_t apic_id(const apic &) const noexcept;
            void apic_eoi(const apic &) const noexcept;
            bool apic_init_local(const apic &) const noexcept;
            bool apic_send(const apic &, uint32_t target, uint32_t command) const noexcept;
            [[nodiscard]] uint32_t current_id() const noexcept;
            bool prepare_aps(const syle_boot_info &, const topology &, void (*)(void *), void *const *, unsigned,
                             ap_ref *out) const noexcept;
            [[nodiscard]] ap_start_result start_ap(ap_ref, const apic &) const noexcept;
            // Alternative to prepare_aps for BSP-driven kernel workers. Start each with start_ap.
            [[nodiscard]] bool prepare_workers(const syle_boot_info &, const topology &, wake_mode, unsigned count,
                                               ap_ref *out) const noexcept;
            // Serialized BSP only. Callbacks run on the AP stack with IF clear and must preserve it.
            // pending retains the context until wait returns done or fault. A zero spin budget polls once.
            [[nodiscard]] call_result call(ap_ref, ap_callback, void *, unsigned spins) const noexcept;
            [[nodiscard]] call_result wait(ap_ref, unsigned spins) const noexcept;
            [[nodiscard]] call_result park(ap_ref, unsigned spins) const noexcept;
            [[nodiscard]] uint64_t ap_stack_top(ap_ref) const noexcept;
            [[nodiscard]] bool ap_online(ap_ref) const noexcept;
            [[nodiscard]] bool read_ap_fault(ap_ref, ap_fault &) const noexcept;
            void publish_online(ap_ref) const noexcept;
            void set_ipi_handler(void (*)(void *), void *) const noexcept;
    };

    [[nodiscard]] svc &ref() noexcept;

}  // namespace krnl::cpu

#endif /* SYLE_KRNL_CPU_HPP */
