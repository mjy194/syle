#ifndef SYLE_HV_MEM_VMEM_HPP
#define SYLE_HV_MEM_VMEM_HPP
#include "../../hv/vmx/ept.hpp"
#include "mem_region.hpp"

namespace syle {
    /* VM-owned region inventory over a bound hardware EPT. */
    class vmem final {
        public:
            vmem(ept &, region_slot *, size_t capacity, const void *machine) noexcept;
            // All region storage/backend callbacks remain resident and immutable while
            // registered; vmem owns registration, not the borrowed backing RAM/device.
            bool add(const mem_region &) noexcept;
            const mem_region *find(uint64_t gpa) const noexcept;
            bool remove(uint64_t region_base) noexcept;
            bool protect(uint64_t region_base, unsigned permissions) noexcept;
            bool refresh_types() noexcept;
            bool synchronize() noexcept;
            bool publish() noexcept;

            bool ready() const noexcept {
                return _published && !_region_busy && !_region_failed && _ept->ready();
            }

            bool close_regions() noexcept;
            ~vmem() noexcept;
            vmem(const vmem &) = delete;
            vmem &operator=(const vmem &) = delete;
            vmem(vmem &&) = delete;
            vmem &operator=(vmem &&) = delete;

            bool failed() const noexcept {
                return _region_failed || _ept->failed();
            }

            void suspend() noexcept {
                _published = false;
            }

            bool try_close() noexcept;
            bool closed() const noexcept;

        private:
            ept *_ept{};
            region_slot *_regions{};
            size_t _capacity{};
            bool _region_busy{}, _region_failed{}, _published{};
            const void *_machine;
    };
}  // namespace syle
#endif
