#ifndef SYLE_CORE_VM_HPP
#define SYLE_CORE_VM_HPP

#include "../guest_control.h"

namespace syle {

class vmm;

/* The one VM admitted by this management backend. The C execution backend
 * still owns its native firmware data; this object owns lifecycle policy and
 * its stable handle generation. No second control state machine is retained. */
class vm final {
public:
    vm() noexcept = default;
    ~vm() noexcept;
    vm(const vm&) = delete;
    vm& operator=(const vm&) = delete;
    vm(vm&&) = delete;
    vm& operator=(vm&&) = delete;

    [[nodiscard]] int64_t call(uint64_t caller, uint64_t operation,
                               uint64_t handle, uint64_t argument) noexcept;
    [[nodiscard]] int64_t owner_exit(uint64_t caller) noexcept;

    /* Borrowed C records use these same operations. They add no state and do
     * not transfer lifetime ownership from their C caller. */
    static void initialize_legacy(guest_control&, uint64_t manager,
                                   const guest_backend*, void*) noexcept;
    [[nodiscard]] static int64_t call_legacy(guest_control&, uint64_t caller,
        uint64_t operation, uint64_t handle, uint64_t argument) noexcept;
    [[nodiscard]] static int64_t owner_exit_legacy(guest_control&, uint64_t caller) noexcept;

private:
    friend class vmm;
    void initialize(uint64_t manager, const guest_backend*, void*) noexcept;
    [[nodiscard]] static int64_t dispose(guest_control&) noexcept;
    [[nodiscard]] static int64_t call_locked(guest_control&, uint64_t operation,
                                            uint64_t handle, uint64_t argument) noexcept;
    guest_control _state{};
};

} // namespace syle
#endif
