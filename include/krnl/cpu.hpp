#ifndef SYLE_KRNL_CPU_HPP
#define SYLE_KRNL_CPU_HPP

#include <cstddef>
#include <cstdint>

namespace krnl::cpu {

    inline constexpr uint32_t kMaxCores = 128u;
    inline constexpr uint32_t kInvalidCore = UINT32_MAX;

    enum class call_sts : uint8_t {
        ok,
        busy,
        timeout,
        offline,
        invalid,
        fault,
    };

    using task_fn = bool (*)(void *) noexcept;
    using prep_fn = void (*)(void *) noexcept;
    using bsp_fn = bool (*)(uint64_t) noexcept;

    struct fault_info final {
        uint64_t vec{};
        uint64_t err{};
        uint64_t rip{};
        uint64_t cr2{};
    };

    struct caps_info final {
        bool x2apic{};
        bool vmx{};
        bool svm{};
        bool inv_tsc{};
        uint8_t phys_bits{};
    };

    // Single-core handle (flat value wrapper over logical core index 0..kMaxCores-1).
    class core final {
        public:
            constexpr core() noexcept = default;
            explicit constexpr core(uint32_t id) noexcept : _id(id) {}

            [[nodiscard]] constexpr explicit operator bool() const noexcept { return _id < kMaxCores; }
            [[nodiscard]] constexpr uint32_t id() const noexcept { return _id; }

            [[nodiscard]] bool on() const noexcept;
            [[nodiscard]] uint32_t apic_id() const noexcept;
            [[nodiscard]] uint32_t smt() const noexcept;

            // Allocate a unique non-zero (target_core, slot, generation) request token from the slot manager.
            [[nodiscard]] uint64_t next_token() const noexcept;
            // Synchronous remote call with timeout isolation and mandatory non-zero retirement token.
            [[nodiscard]] call_sts call(task_fn fn, void *arg, uint64_t tok, uint32_t spins = 0u) const noexcept;
            // Synchronous remote call with resident-argument preparation executed only after slot ownership is acquired.
            [[nodiscard]] call_sts call(task_fn fn, void *arg, prep_fn prep, void *prep_arg,
                                        uint64_t tok, uint32_t spins = 0u) const noexcept;
            // Asynchronous dispatch + join (mandatory non-zero retirement token).
            [[nodiscard]] call_sts disp(task_fn fn, void *arg, uint64_t tok) const noexcept;
            [[nodiscard]] call_sts disp(task_fn fn, void *arg, prep_fn prep, void *prep_arg,
                                        uint64_t tok) const noexcept;
            [[nodiscard]] call_sts join(bool &res, uint32_t spins = 0u) const noexcept;
            // Wake / IPI kick.
            [[nodiscard]] bool kick() const noexcept;
            // Drain pending work on this core (returns false while quarantined).
            [[nodiscard]] bool drain(uint32_t spins = 0u) const noexcept;
            // Check whether this core's worker slot is currently quarantined after a timeout.
            [[nodiscard]] bool quarantined() const noexcept;
            // Consume retirement receipt for a previously timed-out call token and release quarantine.
            [[nodiscard]] bool retired(uint64_t tok) const noexcept;
            [[nodiscard]] bool ack_quarantine(uint64_t tok, bool *out_result = nullptr) const noexcept;
            // Read latched fault information from an AP core.
            [[nodiscard]] bool fault(fault_info &out) const noexcept;

        private:
            uint32_t _id{kInvalidCore};
    };

    // Global CPU capabilities (flat free functions).
    [[nodiscard]] uint32_t cnt() noexcept;
    [[nodiscard]] core cur() noexcept;
    [[nodiscard]] core bsp() noexcept;
    [[nodiscard]] core at(uint32_t idx) noexcept;
    [[nodiscard]] caps_info caps() noexcept;

    // IPI-driven value-only request from AP to BSP (e.g. cross-core INVEPT) with timeout quarantine.
    void set_bsp_handler(bsp_fn fn) noexcept;
    [[nodiscard]] bool req_bsp(uint64_t val, uint32_t spins = 0u) noexcept;
    [[nodiscard]] bool bsp_quarantined() noexcept;
    [[nodiscard]] uint64_t bsp_quarantined_token() noexcept;
    [[nodiscard]] bool ack_bsp_quarantine(uint64_t tok, bool *out_result = nullptr) noexcept;

    // Per-CPU native VMX/MSR fault recovery slot.
    [[nodiscard]] volatile uint64_t *fault_slot() noexcept;

    // Host execution context enter/leave (supervisor CR3 + kernel data selectors).
    namespace ctx {
        struct sels final {
            uint16_t ds{}, es{}, ss{};
        };

        struct state final {
            uint64_t caller_cr3{};
            uint64_t krnl_cr3{};
            sels saved_sels{};
            bool active{};
        };

        [[nodiscard]] bool enter(state &s) noexcept;
        [[nodiscard]] bool leave(state &s) noexcept;
    }  // namespace ctx

    // Interrupt vector registration and local APIC EOI.
    namespace irq {
        using stub_fn = void (*)();

        [[nodiscard]] bool reg(uint8_t vec, stub_fn fn) noexcept;
        [[nodiscard]] bool unreg(uint8_t vec) noexcept;
        void eoi() noexcept;
    }  // namespace irq

    // Monotonic timer / TSC queries.
    namespace tmr {
        [[nodiscard]] uint64_t tsc() noexcept;
        [[nodiscard]] uint64_t tsc_khz() noexcept;
        [[nodiscard]] uint64_t origin() noexcept;
        [[nodiscard]] uint64_t now_ns() noexcept;
    }  // namespace tmr

}  // namespace krnl::cpu

#endif /* SYLE_KRNL_CPU_HPP */
