#include "../hv/vmx_session.hpp"

extern "C" {
    #include "../../hv/linux_vcpu_host.h"
}

namespace {
    bool owns_page(const void *context, uint64_t page) {
        const auto &m = *static_cast<const linux_guest_memory *>(context);
        for (auto p : m.pages)
            if (p == page)
                return true;
        for (auto p : m.tables)
            if (p == page)
                return true;
        return false;
    }

    bool prepare(const void *context, const lvp_caps *caps, lvp_plan *plan) {
        return lvp_prepare(static_cast<const linux_guest_memory *>(context), caps, plan);
    }

    syle::vmx_guest_binding binding(const linux_guest_memory &memory) {
        return {&memory, memory.eptp, owns_page, prepare};
    }
}  // namespace

bool lvh_open(lvh_context *c, const lvh_ops *ops, const linux_guest_memory *memory, uint64_t rsp, uint64_t rip) {
    if (c)
        c->open_stage = 1;
    return c && memory && syle::vmx_session(*c).open(ops, binding(*memory), rsp, rip);
}

bool lvh_open_roles(lvh_context *c, const lvh_ops *ops, const linux_guest_memory *memory, uint64_t rsp, uint64_t rip,
                    sg_allocate_role_fn allocate) {
    if (!allocate)
        return false;
    if (c)
        c->open_stage = 1;
    return c && memory && syle::vmx_session(*c).open(ops, binding(*memory), rsp, rip, allocate);
}

bool lvh_rebind_vmcs(lvh_context *c, const linux_guest_memory *memory, uint64_t rsp, uint64_t rip) {
    return c && memory && syle::vmx_session(*c).rebind(binding(*memory), rsp, rip);
}

bool lvh_rebind_vmcs_roles(lvh_context *c, const linux_guest_memory *memory, uint64_t rsp, uint64_t rip,
                           sg_allocate_role_fn allocate) {
    return c && memory && allocate && syle::vmx_session(*c).rebind(binding(*memory), rsp, rip, allocate);
}
