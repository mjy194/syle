#ifndef SYLE_VM_VCPU_STATE_HPP
#define SYLE_VM_VCPU_STATE_HPP

#include "../../hv/vmx/cpu_native.h"
#include "events.h"
#include "ext/debug.h"
#include "state.h"

namespace syle {
    class hvcpu;

    /* View over the authoritative software GPR bank and selected VMCS. */
    class cpu_registers final {
        public:
            cpu_registers(uint64_t *gpr, const cpu_vmcs_io &io) noexcept : _gpr(gpr), _io(io) {}

            bool read(unsigned, uint64_t &) const noexcept;
            bool write(unsigned, uint64_t) noexcept;

        private:
            uint64_t *_gpr;
            cpu_vmcs_io _io;
    };

    /* Borrowed entry-state view over resident native/debug/event records. */
    class cpu_entry_state final {
        public:
            bool bind(const cpu_state_binding &state) noexcept {
                if (!state.native || !state.debug || !state.gp || !state.debug_pf || !state.event)
                    return false;
                if (_binding.native)
                    return _binding.native == state.native && _binding.debug == state.debug &&
                           _binding.gp == state.gp && _binding.debug_pf == state.debug_pf &&
                           _binding.event == state.event;
                _binding = state;
                return true;
            }

            bool ready() const noexcept {
                if (!_binding.native)
                    return true;
                const auto &n = *_binding.native;
                return n.enabled && n.resume <= 1 && !_binding.debug->failed && !_binding.debug->busy &&
                       events_valid(*_binding.gp, *_binding.debug_pf, *_binding.event);
            }

            static bool events_valid(const vcpu_gp_event &gp, const vcpu_debug_pf &pf,
                                     const struct vcpu_event_commit &event) noexcept {
                if (gp.failed || gp.busy || pf.failed || pf.busy || event.failed || event.busy)
                    return false;
                if (event.vector && event.vector != 2 && !vcpu_lapic_irq_vector_valid(event.vector))
                    return false;
                return static_cast<unsigned>(gp.pending) + static_cast<unsigned>(pf.pending) + (event.vector != 0) <= 1;
            }

        private:
            cpu_state_binding _binding{};
    };

    /* Owns logical Guest register image and pending modifications. */
    class cpu_state final {
        public:
            explicit cpu_state(hvcpu &hardware) noexcept : _hardware(hardware) {}

            cpu_state(const cpu_state &) = delete;
            cpu_state &operator=(const cpu_state &) = delete;

            bool read(cpu_register, uint64_t &) noexcept;
            bool stage(cpu_register, uint64_t) noexcept;
            bool read_extended(lvs_image &) noexcept;
            bool stage_extended(const lvs_image &) noexcept;
            bool pending() const noexcept;

            bool valid() const noexcept {
                return !_failed;
            }

        private:
            friend class vcpu;
            bool prepare() noexcept;
            void exited(bool captured) noexcept;
            bool select() noexcept;
            hvcpu &_hardware;
            uint64_t _registers[CPU_REGISTER_COUNT]{};
            bool _dirty[CPU_REGISTER_COUNT]{};
            lvs_image _extended{};
            uint64_t _identity{};
            bool _extended_dirty{}, _failed{}, _running{};
    };

}  // namespace syle
#endif /* SYLE_VM_VCPU_STATE_HPP */
