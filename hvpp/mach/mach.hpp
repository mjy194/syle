#ifndef SYLE_MACH_MACH_HPP
#define SYLE_MACH_MACH_HPP

#include <stddef.h>
#include <stdint.h>

#include <hv/hv.hpp>
#include "../vm/vm.hpp"
#include "../vmm/admit.hpp"
#include "../vmm/quota.hpp"

namespace syle {

    struct mach_cfg {
            uint32_t vcpus{};
            uint64_t ram_sz{};
            uint64_t mmio_base{};
            uint64_t mmio_sz{};
            const void *fw_img{};
            size_t fw_sz{};
            bool nested{};
            bool pci_pt{};
            const uint16_t *pt_bdfs{};
            unsigned pt_count{};
    };

    /* VM assembler & reverse-order teardown coordinator sitting between VMM and VM.
     * Plans Low/High RAM, MMIO hole, and Firmware ROM; requests physical extents from
     * memmgr and passthrough grants from devmgr; binds them into vm's vmem and bus. */
    class machine final {
        public:
            static constexpr uint64_t kPageSize = 4096u;
            static constexpr size_t kMaxPtGrants = ::vmm::admit::kMaxGuestSlots;
            static constexpr uint8_t kPermRwx = 7u;
            static constexpr uint8_t kPermRx = 5u;
            static constexpr uint8_t kMemTypeWb = 6u;

            constexpr machine() noexcept = default;
            machine(const machine &) = delete;
            machine &operator=(const machine &) = delete;
            machine(machine &&) = delete;
            machine &operator=(machine &&) = delete;

            /* Requires an exclusive, clean resource pool for vm_id (zero active or retained
             * grants in mm and dm); rejects before any side effects if vm_id is already in use. */
            [[nodiscard]] bool build(const mach_cfg &cfg, ::vmm::quota &mm, ::vmm::admit &dm, hv &arch, vm &dst,
                                     uint64_t vm_id = 1) noexcept;
            [[nodiscard]] bool reset(vm &dst) noexcept;
            [[nodiscard]] bool try_teardown(::vmm::quota &mm, ::vmm::admit &dm, vm &dst) noexcept;

            [[nodiscard]] bool built() const noexcept { return _built; }
            [[nodiscard]] bool failed() const noexcept { return _failed; }
            [[nodiscard]] uint64_t vm_id() const noexcept { return _vm_id; }
            [[nodiscard]] uint64_t low_ram_size() const noexcept { return _low_ram_sz; }
            [[nodiscard]] uint64_t high_ram_base() const noexcept { return _high_ram_base; }
            [[nodiscard]] uint64_t high_ram_size() const noexcept { return _high_ram_sz; }
            [[nodiscard]] uint64_t fw_gpa() const noexcept { return _fw_gpa; }
            [[nodiscard]] unsigned pt_assigned_count() const noexcept {
                unsigned n = 0;
                for (unsigned i = 0; i < _pt_count; ++i) {
                    if (_pt_active[i])
                        ++n;
                }
                return n;
            }

        private:
            bool rollback_partial(::vmm::quota &mm, ::vmm::admit &dm, vm &dst) noexcept;

            mach_cfg _cfg{};
            uint64_t _vm_id{};
            uint64_t _low_ram_sz{};
            uint64_t _high_ram_base{};
            uint64_t _high_ram_sz{};
            uint64_t _fw_gpa{};
            ::vmm::mem_grant _low_grant{};
            ::vmm::mem_grant _high_grant{};
            ::vmm::mem_grant _fw_grant{};
            ::vmm::pt_grant _pt_grants[kMaxPtGrants]{};
            bool _pt_active[kMaxPtGrants]{};
            unsigned _pt_count{};
            bool _low_mapped{};
            bool _high_mapped{};
            bool _fw_mapped{};
            bool _stubs_registered{};
            bool _built{};
            bool _failed{};
            bool _busy{};
    };

}  // namespace syle

#endif /* SYLE_MACH_MACH_HPP */
