#ifndef SYLE_HV_MEM_VMEM_HPP
#define SYLE_HV_MEM_VMEM_HPP
#include "hvmem.hpp"

namespace syle {
/* Logical firmware memory lifetime, tied to the sole registered VM identity.
 * GPA layout and borrowed paging policies remain in the original C bank until
 * their independent migration; this object never keeps a second page list. */
class vmem final {
public:
    vmem(hvmem&, const void* machine) noexcept;
    ~vmem() noexcept;
    vmem(const vmem&) = delete;
    vmem& operator=(const vmem&) = delete;
    vmem(vmem&&) = delete;
    vmem& operator=(vmem&&) = delete;

    bool prepare(const sg_memory_ops&, const void*, size_t,
                 const void*, size_t, unsigned) noexcept;
    bool prepare_reuse(bool retained) const noexcept;
    bool warm_reset(const uint8_t*, size_t) noexcept;
    bool retain() noexcept;
    bool try_close() noexcept;
    bool closed() const noexcept;

private:
    hvmem& _memory;
    const void* _machine;
};
}
#endif
