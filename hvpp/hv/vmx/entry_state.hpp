#pragma once
#include "vp_internal.hpp"

namespace syle::vmx {
    // VMCS01 delivery depends on the current VMCS, not an earlier exit snapshot.
    // VMCS02 receives its own controls from the nested owner.
    enum class delivery { ready, deferred, fault };

    template <typename RequestWindow>
    [[nodiscard]] delivery stage_delivery(const session &core, const vmx_ops &ops, const hv_event *event,
                                          const volatile void *vapic, uint8_t threshold, bool timer,
                                          RequestWindow request_window) noexcept {
        constexpr uint32_t tpr_field = 0x401cu;
        uint64_t primary{};
        if (vapic && !core.read_vmcs(kVmcsPrimaryControls, primary)) return delivery::fault;
        const bool tpr_shadow = vapic && (primary & (UINT64_C(1) << 21));
        const unsigned tpr = vapic ? static_cast<const volatile uint8_t *>(vapic)[0x80u] >> 4 : 0u;
        bool blocked_if = false, blocked_tpr = false;
        unsigned vector_class = 0;
        if (event && event->type == event_type::ext_irq) {
            uint64_t intr{}, flags{};
            if (!core.read_vmcs(kVmcsGuestInterruptibility, intr) || !core.read_vmcs(kVmcsGuestRflags, flags))
                return delivery::fault;
            blocked_if = (intr & 3u) || !(flags & 0x200u);
            vector_class = event->vector >> 4;
            blocked_tpr = vapic && vector_class <= tpr;
        }
        const bool defer = blocked_if || blocked_tpr;
        if (defer && !vmcs_codec::vmcs_write(ops, kVmcsEntryIntrInfo, 0u)) return delivery::fault;
        if (blocked_if && !request_window()) return delivery::fault;
        if (tpr_shadow) {
            const unsigned requested = threshold & 0xfu;
            const unsigned effective = blocked_tpr ? vector_class : (requested <= tpr ? requested : 0u);
            if (!vmcs_codec::vmcs_write(ops, tpr_field, effective)) return delivery::fault;
        }
        if (timer && !vmcs_codec::vmcs_write(ops, kVmcsGuestPreemptTimer, 0x4000u)) return delivery::fault;
        return defer ? delivery::deferred : delivery::ready;
    }

    // A single VM-entry borrows live host registers. Keep their originals here,
    // never in VP storage. Only publish a complete guest sample after restoring
    // all host state. Hardware MSR lists remain backed by the VP's pinned page.
    class entry_state final {
        public:
            struct guest {
                hv_xstate &xs;
                uint64_t required;
                uint64_t *msrs[6];
            };

            entry_state(const session::transport_ops &transport, bool &permanent_quarantine,
                        void *ctx, guest target) noexcept
                : _ops(transport), _permanent_quarantine(permanent_quarantine), _ctx(ctx), _guest(target) {}
            entry_state(const entry_state &) = delete;
            entry_state &operator=(const entry_state &) = delete;
            ~entry_state() noexcept {
                if (_restore_xs || _restore_count) __builtin_trap();
            }

            [[nodiscard]] hv_status prepare(void *list, uint64_t pa, bool &programmed) noexcept {
                if (_ops.xstate_save && _ops.xstate_load) {
                    if (!_ops.xstate_save(_ctx, &_host_xs)) return hv_status::hw_fault;
                    _restore_xs = true;
                    if (!_ops.xstate_load(_ctx, &_guest.xs, true)) return abort();
                }
                if (!_ops.read_msr || !_ops.write_msr) return hv_status::ok;
                // VMCS list addresses can be cached, but host register values
                // belong to this entry, even with no intervening VMCS switch.
                for (size_t i = 0; i < count; ++i)
                    if (!_ops.read_msr(_ctx, ids[i], &_host_msrs[i])) return abort();
                if (list) {
                    _list = static_cast<hv_msr_swap_entry *>(list);
                    auto *host = reinterpret_cast<hv_msr_swap_entry *>(static_cast<unsigned char *>(list) + 2048u);
                    for (size_t i = 0; i < count; ++i) {
                        host[i] = {ids[i], 0u, _host_msrs[i]};
                        _list[i] = {ids[i], 0u, *_guest.msrs[i]};
                    }
                    if (!programmed) {
                        const auto &ops = _ops.session->ops;
                        if (!vmcs_codec::vmcs_write(ops, kVmcsExitMsrStoreAddr, pa) ||
                            !vmcs_codec::vmcs_write(ops, kVmcsEntryMsrLoadAddr, pa) ||
                            !vmcs_codec::vmcs_write(ops, 0x2008u, pa + 2048u) ||
                            !vmcs_codec::vmcs_write(ops, kVmcsExitMsrStoreCount, count) ||
                            !vmcs_codec::vmcs_write(ops, 0x4010u, count) ||
                            !vmcs_codec::vmcs_write(ops, kVmcsEntryMsrLoadCount, count))
                            return abort();
                        programmed = true;
                    }
                } else {
                    for (size_t i = 0; i < count; ++i) {
                        _restore_count = i + 1; // A failing transport may already have written the MSR.
                        if (!_ops.write_msr(_ctx, ids[i], *_guest.msrs[i])) return abort();
                    }
                }
                return hv_status::ok;
            }

            [[nodiscard]] hv_status abort() noexcept {
                return restore() ? hv_status::hw_fault : hv_status::host_dirty;
            }

            [[nodiscard]] hv_status finish() noexcept {
                const bool save_msrs = _list || _restore_count;
                const bool save_xs = _restore_xs;
                uint64_t values[count]{};
                if (save_msrs) {
                    for (size_t i = 0; i < count; ++i) {
                        if (_list) values[i] = _list[i].value;
                        else if (!_ops.read_msr(_ctx, ids[i], &values[i])) return abort();
                    }
                }
                hv_xstate sample = _guest.xs;
                if (save_xs && !_ops.xstate_save(_ctx, &sample)) return abort();
                if (!restore()) return hv_status::host_dirty;
                if (save_msrs)
                    for (size_t i = 0; i < count; ++i) *_guest.msrs[i] = values[i];
                if (save_xs) {
                    __builtin_memcpy(_guest.xs.fxsave, sample.fxsave, kHvXstateFxsaveBytes);
                    _guest.xs.xstate_bv = sample.xstate_bv;
                    if ((_guest.required & kHvXstateCapXcr0) && sample.xcr0) _guest.xs.xcr0 = sample.xcr0;
                }
                return hv_status::ok;
            }

        private:
            static constexpr uint32_t ids[] = {kMsrStar, kMsrLstar, kMsrCstar, kMsrSfmask, kMsrKernelGsBase, kMsrTscAux};
            static constexpr size_t count = sizeof(ids) / sizeof(ids[0]);
            const session::transport_ops &_ops;
            bool &_permanent_quarantine;
            void *_ctx;
            guest _guest;
            hv_xstate _host_xs{};
            uint64_t _host_msrs[count]{};
            hv_msr_swap_entry *_list{};
            size_t _restore_count{};
            bool _restore_xs{};

            bool restore() noexcept {
                bool clean = true;
                while (_restore_count) {
                    const auto i = --_restore_count;
                    if (!_ops.write_msr(_ctx, ids[i], _host_msrs[i])) clean = false;
                }
                if (_restore_xs && !_ops.xstate_load(_ctx, &_host_xs, false)) clean = false;
                _restore_xs = false;
                if (!clean) {
                    // Neither VMCLEAR nor a successful page release recovers
                    // unknown host registers. Keep cleanup from lifting this latch.
                    _permanent_quarantine = true;
                    _ops.session->quarantined = true;
                }
                return clean;
            }
    };
}  // namespace syle::vmx
