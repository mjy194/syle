#pragma once
#include <stdint.h>

#include "ept_tables.h"

namespace syle::vmx {
    // Four-level EPT and explicit lifetime/synchronization over resident providers.
    // No GPA layout, Guest OS or device policy. Callbacks must not reenter.
    struct ept_control {
            void *context;
            bool (*quiescent)(void *);                  // excludes all entries for the duration of edits
            bool (*invalidate)(void *, uint64_t eptp);  // every CPU that used this EPT
            bool (*detached)(void *);                   // no VMCS or other producer can reference the root
            bool (*release_tables)(void *);             // all provider-owned tokens, retains failures
    };

    struct ept_caps {
            unsigned physical_bits;
            bool walk4, writeback, large_pages, invept;
    };

    class ept final {
        public:
            ept() noexcept = default;

            ~ept() noexcept {
                if (_initialized)
                    __builtin_trap();
            }

            ept(const ept &) = delete;
            ept &operator=(const ept &) = delete;
            bool initialize(const ept_caps &, const hv_ept_pages &, const ept_control &) noexcept;
            hv_ept_result map(uint64_t, uint64_t, uint64_t, unsigned, unsigned, bool large = true) noexcept;
            hv_ept_result unmap(uint64_t, uint64_t) noexcept;
            hv_ept_result protect(uint64_t, uint64_t, unsigned) noexcept;
            hv_ept_result retype(uint64_t, uint64_t, unsigned) noexcept;
            hv_ept_result translate(uint64_t, hv_ept_mapping &) const noexcept;
            bool can_edit() noexcept;
            bool synchronize() noexcept;
            bool publish() noexcept;
            bool close() noexcept;

            bool closed() const noexcept {
                return !_initialized;
            }

            bool closing() const noexcept {
                return _closing;
            }

            bool ready() const noexcept {
                return _initialized && _used && !_busy && !_dirty && !_failed && !_closing && _view.root;
            }

            bool failed() const noexcept {
                return _failed;
            }

            uint64_t eptp() const noexcept {
                return _view.root ? _view.root | 0x1e : 0;
            }

            static bool leaf(uint64_t address, unsigned physical_bits, unsigned page_shift, unsigned permissions,
                             unsigned memory_type, uint64_t &entry) noexcept {
                if (physical_bits < 32 || physical_bits > 52 || (page_shift != 12 && page_shift != 21) ||
                    !permissions || permissions > 7 || !(permissions & 1) ||
                    (memory_type != 0 && memory_type != 1 && memory_type != 4 && memory_type != 5 && memory_type != 6))
                    return false;
                const uint64_t size = UINT64_C(1) << page_shift;
                if ((address & (size - 1)) || address > (UINT64_C(1) << physical_bits) - size)
                    return false;
                entry =
                    address | permissions | (static_cast<uint64_t>(memory_type) << 3) | (page_shift == 21 ? 128u : 0u);
                return true;
            }

        private:
            bool begin() noexcept;
            hv_ept_result finish(hv_ept_result) noexcept;
            hv_ept_view _view{};
            ept_control _control{};
            bool _initialized{}, _used{}, _dirty{}, _failed{}, _closing{}, _busy{}, _close_invalidated{};
    };
}  // namespace syle::vmx
