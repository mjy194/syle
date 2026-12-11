#ifndef SYLE_VM_VCPU_STATE_H
#define SYLE_VM_VCPU_STATE_H

#include "../../hv/abi/arch_state.h"

#ifdef __cplusplus
extern "C++" {
    extern "C" {
#endif

    struct lvn_context;
    struct fbd_bank;
    struct vcpu_gp_event;
    struct vcpu_debug_pf;
    struct vcpu_event_commit;

    struct cpu_state_binding {
            struct lvn_context *native;
            struct fbd_bank *debug;
            struct vcpu_gp_event *gp;
            struct vcpu_debug_pf *debug_pf;
            struct vcpu_event_commit *event;
    };

    bool cpu_local_events_valid(const struct vcpu_gp_event *, const struct vcpu_debug_pf *,
                                const struct vcpu_event_commit *);
    bool syle_vcpu_bind_state(struct lvs_state *, const struct cpu_state_binding *);

#ifdef __cplusplus
    }
#endif


#ifdef __cplusplus
#include "../../hv/abi/cpu_abi.h"
#include "events.h"
#include "ext/debug.h"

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
                return syle_lvn_context_ready(_binding.native) && !_binding.debug->failed && !_binding.debug->busy &&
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
            explicit cpu_state(hvcpu &hardware) noexcept : _hardware(&hardware) {}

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
            bool stage_sipi(uint8_t vec) noexcept {
                if (pending())
                    return false;
                uint64_t before;
                if (!read(CPU_CS_SELECTOR, before) || !read(CPU_CS_BASE, before) || !read(CPU_RIP, before))
                    return false;
                _registers[CPU_CS_SELECTOR] = uint64_t{vec} << 8;
                _registers[CPU_CS_BASE] = uint64_t{vec} << 12;
                _registers[CPU_RIP] = 0;
                _dirty[CPU_CS_SELECTOR] = _dirty[CPU_CS_BASE] = _dirty[CPU_RIP] = true;
                return true;
            }
            void cancel_sipi() noexcept {
                _dirty[CPU_CS_SELECTOR] = _dirty[CPU_CS_BASE] = _dirty[CPU_RIP] = false;
            }

            bool rebind_hardware(hvcpu &hardware) noexcept {
                if (_running || _failed || pending())
                    return false;
                _hardware = &hardware;
                _identity = 0;
                return true;
            }
            void detach_hardware(hvcpu &fallback) noexcept {
                _hardware = &fallback;
                _identity = 0;
            }
            void exited(bool captured) noexcept;
            bool select() noexcept;
            hvcpu *_hardware;
            uint64_t _registers[CPU_REGISTER_COUNT]{};
            bool _dirty[CPU_REGISTER_COUNT]{};
            lvs_image _extended{};
            uint64_t _identity{};
            bool _extended_dirty{}, _failed{}, _running{};
    };

}  // namespace syle
}
#endif /* __cplusplus */

#endif /* SYLE_VM_VCPU_STATE_H */
