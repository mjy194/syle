#ifndef SYLE_HV_HOST_LANE_HPP
#define SYLE_HV_HOST_LANE_HPP

#include <cstdint>

#include "host_lane.h"

namespace syle {

    using host_lane_id = uint32_t;

    /* Uniform physical execution channel over local BSP or remote AP mailbox.
     * Callers never branch on host-parallel vs single-CPU transport details. */
    struct host_lane_ops {
            void *ctx{};
            bool (*bind_vmcs)(void *ctx, host_lane_id lane, uint64_t vmcs_pa, uint64_t eptp) noexcept {};
            bool (*release_vmcs)(void *ctx, host_lane_id lane, uint64_t vmcs_pa, uint64_t eptp) noexcept {};
            bool (*select_vmcs)(void *ctx, host_lane_id lane, uint64_t vmcs_pa) noexcept {};
            bool (*vmread)(void *ctx, host_lane_id lane, uint32_t field, uint64_t &out) noexcept {};
            bool (*vmwrite)(void *ctx, host_lane_id lane, uint32_t field, uint64_t value) noexcept {};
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
                if (_bound || !count || !ops.bind_vmcs || !ops.release_vmcs || !ops.vmread || !ops.vmwrite)
                    return false;
                _count = count;
                _ops = ops;
                _bound = true;
                return true;
            }

            // Access transport borrows the existing VMCS/session owners. It
            // neither allocates nor releases their resources.
            bool bind_access(uint32_t count, const syle_host_lane_access &access) noexcept {
                if (_bound || !count || !access.read || !access.write)
                    return false;
                _access = access;
                _count = count;
                _bound = true;
                return true;
            }

            bool read(host_lane_id lane, uint32_t field, uint64_t &out) const noexcept {
                if (!_bound || lane >= _count)
                    return false;
                uint64_t value;
                const bool ok = _access.read ? _access.read(_access.context, lane, field, &value)
                                             : _ops.vmread && _ops.vmread(_ops.ctx, lane, field, value);
                if (ok)
                    out = value;
                return ok;
            }

            bool write(host_lane_id lane, uint32_t field, uint64_t value) const noexcept {
                if (!_bound || lane >= _count)
                    return false;
                return _access.write ? _access.write(_access.context, lane, field, value)
                                     : _ops.vmwrite && _ops.vmwrite(_ops.ctx, lane, field, value);
            }

            void reset() noexcept {
                _access = {};
                _ops = {};
                _count = 0;
                _bound = false;
            }

            bool bound() const noexcept {
                return _bound;
            }

            uint32_t lane_count() const noexcept {
                return _count;
            }

            const host_lane_ops &ops() const noexcept {
                return _ops;
            }

        private:
            host_lane_ops _ops{};
            syle_host_lane_access _access{};
            uint32_t _count{};
            bool _bound{};
    };

}  // namespace syle
#endif /* SYLE_HV_HOST_LANE_HPP */
