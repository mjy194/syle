#ifndef SYLE_HV_HOST_LANE_HPP
#define SYLE_HV_HOST_LANE_HPP

#include <cstdint>

#include "host_lane.h"

namespace syle {

    using host_lane_id = uint32_t;

    /* Uniform physical execution channel over local BSP or remote AP mailbox.
     * read/write are required; VMCS/EPT lifecycle hooks are optional when
     * borrowing existing session/EPT owners. */
    struct host_lane_ops {
            void *ctx{};
            bool (*read)(void *ctx, host_lane_id lane, uint32_t field, uint64_t *out) noexcept {};
            bool (*write)(void *ctx, host_lane_id lane, uint32_t field, uint64_t value) noexcept {};
            bool (*bind_vmcs)(void *ctx, host_lane_id lane, uint64_t vmcs_pa, uint64_t eptp) noexcept {};
            bool (*release_vmcs)(void *ctx, host_lane_id lane, uint64_t vmcs_pa, uint64_t eptp) noexcept {};
            bool (*select_vmcs)(void *ctx, host_lane_id lane, uint64_t vmcs_pa) noexcept {};
            bool (*invept)(void *ctx, host_lane_id lane, uint64_t eptp, bool global) noexcept {};
            bool (*kick)(void *ctx, host_lane_id lane) noexcept {};
    };

    /* Bound physical CPU lane pool owned by hv; zero dynamic allocation. */
    class host_lane_pool final {
        public:
            host_lane_pool() noexcept = default;
            host_lane_pool(const host_lane_pool &) = delete;
            host_lane_pool &operator=(const host_lane_pool &) = delete;

            [[nodiscard]] bool bind(uint32_t count, const host_lane_ops &ops) noexcept {
                if (_bound || !count || !ops.read || !ops.write)
                    return false;
                _ops = ops;
                _count = count;
                _bound = true;
                return true;
            }

            /* Convenience wrapper for C access-only transport (borrows VMCS/session owners). */
            [[nodiscard]] bool bind_access(uint32_t count, const syle_host_lane_access &access) noexcept {
                host_lane_ops ops{};
                ops.ctx = access.context;
                ops.read = reinterpret_cast<bool (*)(void *, host_lane_id, uint32_t, uint64_t *) noexcept>(access.read);
                ops.write = reinterpret_cast<bool (*)(void *, host_lane_id, uint32_t, uint64_t) noexcept>(access.write);
                return bind(count, ops);
            }

            [[nodiscard]] bool read(host_lane_id lane, uint32_t field, uint64_t &out) const noexcept {
                if (!_bound || lane >= _count || !_ops.read)
                    return false;
                uint64_t value = 0;
                if (!_ops.read(_ops.ctx, lane, field, &value))
                    return false;
                out = value;
                return true;
            }

            [[nodiscard]] bool write(host_lane_id lane, uint32_t field, uint64_t value) const noexcept {
                if (!_bound || lane >= _count || !_ops.write)
                    return false;
                return _ops.write(_ops.ctx, lane, field, value);
            }

            void reset() noexcept {
                _ops = {};
                _count = 0;
                _bound = false;
            }

            [[nodiscard]] bool bound() const noexcept {
                return _bound;
            }

            [[nodiscard]] bool has_lifecycle() const noexcept {
                return _bound && _ops.bind_vmcs && _ops.release_vmcs;
            }

            [[nodiscard]] uint32_t lane_count() const noexcept {
                return _count;
            }

            [[nodiscard]] const host_lane_ops &ops() const noexcept {
                return _ops;
            }

        private:
            host_lane_ops _ops{};
            uint32_t _count{};
            bool _bound{};
    };

}  // namespace syle
#endif /* SYLE_HV_HOST_LANE_HPP */
