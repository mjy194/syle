#ifndef SYLE_HV_CPU_HVCPU_HPP
#define SYLE_HV_CPU_HVCPU_HPP

#include "../linux_vcpu_state.h"

namespace syle {

// Migration boundary over the existing, address-stable execution bank. The VM
// owns the bank; VMCS/native assembly continue to reference that exact storage.
// This access object is never published to hardware or an asynchronous mailbox.
// A caller pins the physical CPU and excludes reentry for the entire operation.
class hvcpu final {
public:
    explicit hvcpu(lvs_state* data) noexcept : _data(data) {}
    hvcpu(const hvcpu&) = delete;
    hvcpu& operator=(const hvcpu&) = delete;
    hvcpu(hvcpu&&) = delete;
    hvcpu& operator=(hvcpu&&) = delete;

    [[nodiscard]] bool init() noexcept;
    [[nodiscard]] lvs_result run(const lvs_ops*) noexcept;
    [[nodiscard]] bool restore_host(const lvs_ops*) noexcept;

private:
    class host_scope;
    [[nodiscard]] bool aligned() const noexcept;
    [[nodiscard]] lvs_result enter(const lvs_ops&) noexcept;
    lvs_state* _data;
};

} // namespace syle
#endif
