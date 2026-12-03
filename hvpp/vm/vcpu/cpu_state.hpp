#pragma once
#include "architecture.h"

namespace syle {
class hvcpu;

// Owns the logical Guest register image and pending modifications. Clean state
// is read through the execution backend because old exit handlers still write
// native/VMCS banks directly. No mutable reference to the image escapes.
class cpu_state final {
public:
    explicit cpu_state(hvcpu& hardware) noexcept : _hardware(hardware) {}
    cpu_state(const cpu_state&) = delete;
    cpu_state& operator=(const cpu_state&) = delete;

    bool read(cpu_register, uint64_t&) noexcept;
    bool stage(cpu_register, uint64_t) noexcept;
    bool read_extended(lvs_image&) noexcept;
    bool stage_extended(const lvs_image&) noexcept;
    bool pending() const noexcept;
    bool valid() const noexcept { return !_failed; }

private:
    friend class vcpu;
    bool prepare() noexcept;
    void exited(bool captured) noexcept;
    bool select() noexcept;
    hvcpu& _hardware;
    uint64_t _registers[CPU_REGISTER_COUNT]{};
    bool _dirty[CPU_REGISTER_COUNT]{};
    lvs_image _extended{};
    uint64_t _identity{};
    bool _extended_dirty{}, _failed{}, _running{};
};
}
