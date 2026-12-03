#pragma once
#include "../vm/vcpu/state.h"

namespace syle {
    class cpu_controls final {
        public:
            cpu_controls(cpu_control_state &state, const cpu_vmcs_io &io) noexcept : _state(state), _io(io) {}

            cpu_control_result commit(const cpu_control_state &, const cpu_fixed_bits &) noexcept;

        private:
            cpu_control_state &_state;
            cpu_vmcs_io _io;
    };
}  // namespace syle
