#ifndef SYLE_VM_NESTED_ORCHESTRATOR_HPP
#define SYLE_VM_NESTED_ORCHESTRATOR_HPP

#include "../vm_profile.hpp"
#include "orchestrator.h"

namespace syle::vm_nested {

    /* Apply pure VM profile policies onto a nested configuration without platform macros. */
    inline void apply_profile(syle_vm_nested_config &cfg, const syle::vm_profile &profile) noexcept {
        cfg.smp = profile.smp;
        cfg.extended_caps = profile.native_irq_policy;
        cfg.shadow_large = profile.native_irq_policy;
        cfg.virtual_vpid = profile.native_irq_policy;
        cfg.switched_pmu = profile.native_irq_policy;
        cfg.ordering_cache = profile.native_irq_policy;
    }

    class orchestrator final {
        public:
            constexpr orchestrator() noexcept = default;
            orchestrator(const orchestrator &) = delete;
            orchestrator &operator=(const orchestrator &) = delete;
            orchestrator(orchestrator &&) = delete;
            orchestrator &operator=(orchestrator &&) = delete;

            static vmx_nested_caps_config build_caps(const syle_vm_nested_config &cfg) noexcept {
                return syle_vm_nested_build_caps(&cfg);
            }

            static vmx_nested_glue build_glue(const syle_vm_nested_config &cfg) noexcept {
                return syle_vm_nested_build_glue(&cfg);
            }

            /* Returned vmx_nested_insn_io borrows &cfg via io.ctx; cfg must outlive all uses. */
            static vmx_nested_insn_io build_insn_io(const syle_vm_nested_config &cfg) noexcept {
                return syle_vm_nested_build_insn_io(&cfg);
            }
            static vmx_nested_insn_io build_insn_io(const syle_vm_nested_config &&) = delete;

            static bool reset_shadow_all(const syle_vm_nested_config &cfg) noexcept {
                return syle_vm_nested_reset_shadow_all(&cfg);
            }

            static void drop_all(const syle_vm_nested_config &cfg, bool keep_suspended) noexcept {
                syle_vm_nested_drop_all(&cfg, keep_suspended);
            }

            static bool reentry_event(const syle_vm_nested_config &cfg, nested_l1_context &ctx) noexcept {
                return syle_vm_nested_reentry_event(&cfg, &ctx);
            }

            /* One orchestrator owns a single live binding slot; duplicate or invalid bind() calls
             * fail cleanly without mutating an already-active binding. */
            [[nodiscard]] bool bind(vmx_nested_engine &engine, void *cb_ctx,
                                    syle_vm_nested_config (*snapshot)(void *), bool smp,
                                    syle_nested_ops &ops) & noexcept {
                if (_bound || !snapshot)
                    return false;
                const syle_vm_nested_binding prev = _binding;
                _binding = {cb_ctx, snapshot};
                if (!syle_vm_nested_bind_ops(&engine, &_binding, smp, &ops)) {
                    _binding = prev;
                    return false;
                }
                _bound = true;
                return true;
            }
            bool bind(vmx_nested_engine &, void *, syle_vm_nested_config (*)(void *), bool,
                      syle_nested_ops &) && = delete;

        private:
            syle_vm_nested_binding _binding{};
            bool _bound{};
    };

}  // namespace syle::vm_nested

#endif /* SYLE_VM_NESTED_ORCHESTRATOR_HPP */
