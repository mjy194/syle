#include "../hv/vmx/vmx_session.hpp"

extern "C" {
    #include "../../hv/arch/x86/vmx/host_state.h"
    #include "../../hv/firmware_vcpu_host.h"
}

namespace {
    bool owns_page(const void *context, uint64_t page) {
        return fwm_owned_page(static_cast<const firmware_memory *>(context), page);
    }

    bool prepare(const void *context, const lvp_caps *caps, lvp_plan *plan) {
        const auto &m = *static_cast<const firmware_memory *>(context);
        const fwl_request request{m.layout.ram.size, m.layout.code.size, m.layout.vars.size, caps->physical_bits};
        return fvp_reset_plan(&request, m.eptp, caps, plan);
    }

    syle::vmx::vmx_guest_binding binding(const firmware_memory &memory) {
        return {&memory, memory.eptp, owns_page, prepare};
    }
}  // namespace

bool fwh_program_reset(lvh_context *c, uint64_t rsp, uint64_t rip) {
    return vmx_vmcs_program_guest(c) && vmx_host_program_return(c, rsp, rip);
}

bool fwh_open(lvh_context *c, const lvh_ops *ops, const firmware_memory *memory, uint64_t rsp, uint64_t rip) {
    if (c)
        c->open_stage = 1;
    return c && memory && memory->prepared && syle::vmx::vmx_session(*c).open(ops, binding(*memory), rsp, rip);
}

bool fwh_rebind_vmcs(lvh_context *c, const firmware_memory *memory, uint64_t rsp, uint64_t rip) {
    return c && memory && memory->prepared && syle::vmx::vmx_session(*c).rebind(binding(*memory), rsp, rip);
}
