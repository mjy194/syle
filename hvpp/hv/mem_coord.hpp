#ifndef SYLE_HV_MEM_MEM_COORD_HPP
#define SYLE_HV_MEM_MEM_COORD_HPP
#include "memory_api.h"

namespace syle {
    /* The production firmware adapter still supplies the existing CPU/Nested/DMA
     * teardown proof. This coordinator belongs to hv through its registered drain
     * service. It does not manufacture typed-root or cache-transition receipts. */
    class mem_coord final {
        public:
            explicit mem_coord(const fwm_cpp_lifecycle_ops &) noexcept;
            ~mem_coord() noexcept;
            mem_coord(const mem_coord &) = delete;
            mem_coord &operator=(const mem_coord &) = delete;
            mem_coord(mem_coord &&) = delete;
            mem_coord &operator=(mem_coord &&) = delete;

            bool bind_provider(const void *) noexcept;
            bool matches(const fwm_cpp_lifecycle_ops &) const noexcept;
            bool can_release(const firmware_memory &) const noexcept;
            bool can_retain(const firmware_memory &) const noexcept;
            void publish() noexcept;
            void released() noexcept;

            bool published() const noexcept {
                return _published;
            }

            const void *provider() const noexcept {
                return _provider;
            }

            const void *machine() const noexcept {
                return _ops.context;
            }

        private:
            fwm_cpp_lifecycle_ops _ops;
            const void *_provider{};
            bool _published{};
    };
}  // namespace syle
#endif
