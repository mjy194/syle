#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C++" {
    extern "C" {
#endif

    struct syle_host_lane_access {
            void *context;
            bool (*read)(void *, uint32_t lane, uint32_t field, uint64_t *);
            bool (*write)(void *, uint32_t lane, uint32_t field, uint64_t);
    };

    bool syle_hv_read_lane(uint32_t, uint32_t, uint64_t *);
    bool syle_hv_write_lane(uint32_t, uint32_t, uint64_t);
#ifdef __cplusplus
    }
#endif

#ifdef __cplusplus
#include <cstdint>

#include "../backend_ops.hpp"

namespace syle {

    using host_lane_id = uint32_t;

    /* Uniform physical execution channel over local BSP or remote AP mailbox.
     * read/write are required; lifecycle & cross-CPU SMP hooks are optional when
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
            /* Cross-CPU SMP primitives (broadcast Stage-2 TLB flush, cache rendezvous, remote enter). */
            bool (*invalidate_stage2)(void *ctx, uint64_t lane_mask, uint64_t root_pointer, bool global) noexcept {};
            bool (*cache_rendezvous)(void *ctx, uint64_t lane_mask) noexcept {};
            bool (*enter_lane)(void *ctx, host_lane_id lane, void *run_ctx) noexcept {};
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

            /* Vendor-neutral logical field read/write translated via the active HV backend. */
            [[nodiscard]] bool read_field(host_lane_id lane, syle_hw_field field, const hv_backend_ops &backend,
                                          uint64_t &out) const noexcept {
                uint32_t native_id = 0;
                if (!backend.encode_field || !backend.encode_field(field, native_id))
                    return false;
                return read(lane, native_id, out);
            }

            [[nodiscard]] bool write_field(host_lane_id lane, syle_hw_field field, const hv_backend_ops &backend,
                                           uint64_t value) const noexcept {
                uint32_t native_id = 0;
                if (!backend.encode_field || !backend.encode_field(field, native_id))
                    return false;
                return write(lane, native_id, value);
            }

            [[nodiscard]] bool invalidate_stage2(uint64_t lane_mask, uint64_t root_pointer,
                                                 bool global = false) const noexcept {
                if (!_bound || !_ops.invalidate_stage2 || !lane_mask)
                    return false;
                return _ops.invalidate_stage2(_ops.ctx, lane_mask, root_pointer, global);
            }

            [[nodiscard]] bool cache_rendezvous(uint64_t lane_mask) const noexcept {
                if (!_bound || !_ops.cache_rendezvous || !lane_mask)
                    return false;
                return _ops.cache_rendezvous(_ops.ctx, lane_mask);
            }

            [[nodiscard]] bool enter_lane(host_lane_id lane, void *run_ctx) const noexcept {
                if (!_bound || lane >= _count || !_ops.enter_lane)
                    return false;
                return _ops.enter_lane(_ops.ctx, lane, run_ctx);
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
}
#endif /* __cplusplus */
