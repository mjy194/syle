#ifndef SYLE_VM_HOST_OPS_HPP
#define SYLE_VM_HOST_OPS_HPP

#include <cstddef>
#include <cstdint>

#include "vclock.hpp"
#include "vcpu/vcpu.hpp"

namespace syle {

    /* Atomic host platform capabilities injected into a VM by kernel/host glue.
     * VM wraps these primitives into its own domain abstractions (vclock, vcpu
     * TSC timebase, GVA memory access) so VM internals never depend on krnl/.
     * tsc_origin MUST share the exact TSC baseline used by sample_ns. */
    struct vm_clock_ops {
            void *ctx{};
            vclock::sample_fn sample_ns{};
            uint64_t tsc_origin{};
            uint64_t tsc_khz{};
            bool freeze_on_pause{true};
    };

    struct vm_guest_mem_ops {
            void *ctx{};
            bool (*read_gva)(void *ctx, uint64_t gva, void *out, size_t len,
                             const hv_sregs &sregs) noexcept {};
            bool (*write_gva)(void *ctx, uint64_t gva, const void *in, size_t len,
                              const hv_sregs &sregs) noexcept {};
            bool (*prepare_write_gva)(void *ctx, uint64_t gva, size_t len,
                                      const hv_sregs &sregs, vcpu::write_span &out) noexcept {};
    };

    struct vm_host_ops {
            vm_clock_ops clock{};
            vm_guest_mem_ops guest_mem{};
    };

}  // namespace syle

#endif /* SYLE_VM_HOST_OPS_HPP */
