#ifndef SYLE_HV_MEM_VMEM_HPP
#define SYLE_HV_MEM_VMEM_HPP
#include "../../hv/mmu.hpp"
#include "../../support/aperture_gate.hpp"
#include "mem_region.hpp"

namespace syle {
    namespace detail { class memory_breakpoints; }
    /* VM-owned GPA region inventory over a vendor-neutral hv_mmu (EPT or NPT). */
    class vmem final {
        public:
            vmem(hv_mmu mmu, region_slot *, size_t capacity, const void *machine) noexcept;
            // All region storage/backend callbacks remain resident and immutable while
            // registered; vmem owns registration, not the borrowed backing RAM/device.
            [[nodiscard]] bool add(const mem_region &) noexcept;
            [[nodiscard]] bool map_ram(uint64_t gpa, const hv_phys_ext &ext, uint8_t perm, uint8_t mtype,
                                       bool large = true) noexcept;
            [[nodiscard]] const mem_region *find(uint64_t gpa) const noexcept;
            [[nodiscard]] bool remove(uint64_t region_base) noexcept;
            [[nodiscard]] bool protect(uint64_t region_base, unsigned permissions) noexcept;
            [[nodiscard]] bool retype(uint64_t region_base, uint8_t mtype) noexcept;
            [[nodiscard]] bool refresh_types() noexcept;
            [[nodiscard]] bool synchronize() noexcept;
            [[nodiscard]] bool publish() noexcept;

            // Short-name aliases matching the finalized hvpp/vm/vmem contract.
            [[nodiscard]] bool unmap(uint64_t gpa) noexcept {
                return remove(gpa);
            }

            [[nodiscard]] bool prot(uint64_t gpa, uint8_t perm) noexcept {
                return protect(gpa, perm);
            }

            [[nodiscard]] bool pub() noexcept {
                return publish();
            }

            [[nodiscard]] bool sync() noexcept {
                return synchronize();
            }

            [[nodiscard]] uint64_t root_pa() const noexcept {
                return _mmu.root_pa();
            }

            [[nodiscard]] bool ready() const noexcept {
                return _published && !_region_busy && !_region_failed && _mmu.ready();
            }

            [[nodiscard]] bool close_regions() noexcept;
            ~vmem() noexcept;
            vmem(const vmem &) = delete;
            vmem &operator=(const vmem &) = delete;
            vmem(vmem &&) = delete;
            vmem &operator=(vmem &&) = delete;

            [[nodiscard]] bool failed() const noexcept {
                return _region_failed || _mmu.failed();
            }

            [[nodiscard]] bool suspend() noexcept {
                detail::aperture_edit edit(_aperture);
                if (!edit)
                    return false;
                _published = false;
                return true;
            }

            [[nodiscard]] bool try_close() noexcept;
            [[nodiscard]] bool closed() const noexcept {
                if ((_aperture && _aperture->borrowed()) || _region_busy || !_mmu.closed())
                    return false;
                for (size_t i = 0; i < _capacity; ++i)
                    if (_regions[i].occupied)
                        return false;
                return true;
            }

        private:
            friend class vm;
            [[nodiscard]] bool has_trapped_aperture(uint64_t base, uint64_t size, uint64_t gpa) const noexcept;

            hv_mmu _mmu{};
            detail::aperture_gate *_aperture{};
            const detail::memory_breakpoints *_breakpoints{};
            region_slot *_regions{};
            size_t _capacity{};
            bool _region_busy{}, _region_failed{}, _published{};
            const void *_machine;
    };
}  // namespace syle
#endif
