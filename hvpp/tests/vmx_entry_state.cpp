#include "../hv/vmx/entry_state.hpp"
#include <cassert>

using namespace syle;
using namespace syle::vmx;

namespace {
    struct fixture {
        vmx_session core{};
        session::transport_ops tr{};
        hv_xstate guest_xs{};
        uint64_t guest_msr[6]{};
        uint64_t live[6]{};
        uint8_t fx{1};
        unsigned reads{}, writes{}, fail_read{}, fail_write{}, restores{};
        unsigned vmwrites{}, fail_vmwrite{};
        uint64_t info{}, payload{}, threshold{}, flags{}, shadow{};
        uint32_t fail_vmread{};
        uint64_t primary{UINT64_C(1) << 21};
        unsigned threshold_writes{};
        bool fail_guest_load{}, fail_guest_save{}, fail_host_load{}, permanent_quarantine{};

        static unsigned index(uint32_t id) {
            constexpr uint32_t ids[]{kMsrStar, kMsrLstar, kMsrCstar, kMsrSfmask, kMsrKernelGsBase, kMsrTscAux};
            for (unsigned i = 0; i < 6; ++i)
                if (ids[i] == id) return i;
            __builtin_trap();
        }

        fixture() {
            for (unsigned i = 0; i < 6; ++i) {
                live[i] = i + 10;
                guest_msr[i] = i + 20;
            }
            guest_xs.fxsave[0] = 2;
            tr.session = &core;
            tr.run_ctx = this;
            tr.vmread = [](void *ctx, uint32_t field, uint64_t *out) noexcept {
                auto &f = *static_cast<fixture *>(ctx);
                assert(field == kVmcsGuestInterruptibility || field == kVmcsGuestRflags || field == kVmcsPrimaryControls);
                *out = field == kVmcsPrimaryControls ? f.primary :
                       field == kVmcsGuestRflags ? f.flags : f.shadow;
                return field != f.fail_vmread;
            };
            tr.xstate_save = [](void *ctx, hv_xstate *out) noexcept {
                auto &f = *static_cast<fixture *>(ctx);
                out->fxsave[0] = f.fx;
                return f.fx == 1 || !f.fail_guest_save;
            };
            tr.xstate_load = [](void *ctx, const hv_xstate *in, bool guest) noexcept {
                auto &f = *static_cast<fixture *>(ctx);
                if (!guest) ++f.restores;
                f.fx = in->fxsave[0];
                return guest ? !f.fail_guest_load : !f.fail_host_load;
            };
            tr.read_msr = [](void *ctx, uint32_t id, uint64_t *out) noexcept {
                auto &f = *static_cast<fixture *>(ctx);
                *out = f.live[index(id)];
                return ++f.reads != f.fail_read;
            };
            tr.write_msr = [](void *ctx, uint32_t id, uint64_t value) noexcept {
                auto &f = *static_cast<fixture *>(ctx);
                f.live[index(id)] = value; // Failure can be reported after the write.
                return ++f.writes != f.fail_write;
            };
            core.ops.context = this;
            core.ops.vmwrite = [](void *ctx, uint32_t field, uint64_t value) noexcept {
                auto &f = *static_cast<fixture *>(ctx);
                if (++f.vmwrites == f.fail_vmwrite) return false;
                if (field == kVmcsEntryIntrInfo) f.info = value;
                if (field == 0x401cu) { ++f.threshold_writes; f.threshold = value; }
                if (field == kVmcsEntryErrCode || field == kVmcsEntryInsnLen) f.payload = value;
                return true;
            };
        }

        entry_state turn() {
            return {tr, permanent_quarantine, this,
                    {guest_xs, 0, {guest_msr, guest_msr + 1, guest_msr + 2,
                                   guest_msr + 3, guest_msr + 4, guest_msr + 5}}};
        }

        void check(unsigned expected, bool dirty = false) const {
            assert(fx == 1 && restores == 1 && core.quarantined == dirty);
            assert(permanent_quarantine == dirty);
            assert(guest_xs.fxsave[0] == expected);
            for (unsigned i = 0; i < 6; ++i) {
                assert(live[i] == i + 10);
                assert(guest_msr[i] == i + 10 * expected);
            }
        }
    };

    void software_swap() {
        for (unsigned i = 0; i <= 27; ++i) {
            fixture f;
            if (i <= 12) f.fail_read = i;
            else if (i <= 24) f.fail_write = i - 12;
            f.fail_guest_load = i == 25;
            f.fail_guest_save = i == 26;
            f.fail_host_load = i == 27;
            auto state = f.turn();
            bool programmed = false;
            auto status = state.prepare(nullptr, 0, programmed);
            if (status == hv_status::ok) {
                assert(f.fx == 2);
                f.fx = 3;
                for (auto &value : f.live) value += 10;
                status = state.finish();
            }
            const bool dirty = (i > 18 && i <= 24) || i == 27;
            assert(status == (dirty ? hv_status::host_dirty : i ? hv_status::hw_fault : hv_status::ok));
            f.check(i ? 2 : 3, dirty);
        }
        fixture f;
        auto state = f.turn();
        bool programmed = false;
        assert(state.prepare(nullptr, 0, programmed) == hv_status::ok);
        assert(state.abort() == hv_status::hw_fault);
        f.check(2);
    }

    void hardware_swap() {
        alignas(4096) hv_msr_swap_entry page[256]{};
        for (unsigned step = 1; step <= 6; ++step) {
            fixture f;
            f.fail_vmwrite = step;
            auto state = f.turn();
            bool programmed = false;
            assert(state.prepare(page, 4096, programmed) == hv_status::hw_fault && !programmed);
            f.check(2);
        }
        fixture f;
        bool programmed = false;
        for (unsigned i = 0; i < 2; ++i) {
            auto state = f.turn();
            f.live[1] = 100 + i;
            assert(state.prepare(page, 4096, programmed) == hv_status::ok && programmed);
            assert(f.vmwrites == 6 && page[129].value == 100 + i && page[1].value == 21 + i);
            ++page[1].value;
            assert(state.finish() == hv_status::ok && f.guest_msr[1] == 22 + i);
        }
    }

    void delivery_checks() {
        fixture f;
        session core;
        assert(core.register_transport(f.tr) == hv_status::ok);
        const hv_event irq{event_type::ext_irq, 0x41, false, 0, 0};
        uint8_t vapic[256]{};
        vapic[0x80] = 0x50;
        bool window_ok = true;
        unsigned windows{};
        auto stage = [&] {
            return stage_delivery(core, f.core.ops, &irq, vapic, 2, true, [&]() noexcept {
                ++windows;
                return window_ok;
            });
        };
        f.fail_vmread = kVmcsGuestInterruptibility;
        assert(stage() == delivery::fault && !f.vmwrites);
        f.fail_vmread = kVmcsGuestRflags;
        assert(stage() == delivery::fault && !f.vmwrites);
        f.fail_vmread = 0;
        for (unsigned i = 1; i <= 3; ++i) {
            f.fail_vmwrite = f.vmwrites + i;
            assert(stage() == delivery::fault);
        }
        window_ok = false;
        assert(stage() == delivery::fault);
        window_ok = true;
        assert(stage() == delivery::deferred && f.threshold == 4);
        const auto before = windows;
        f.flags = 0x202;
        assert(stage() == delivery::deferred && windows == before);
        vapic[0x80] = 0x30;
        f.shadow = 1;
        assert(stage() == delivery::deferred && windows == before + 1 && f.threshold == 2);
        f.shadow = 0;
        assert(stage() == delivery::ready);
        vapic[0x80] = 0x10;
        assert(stage() == delivery::ready && f.threshold == 0);
        f.primary = (UINT64_C(1) << 19) | (UINT64_C(1) << 20); // CR8 exiting fallback.
        const auto threshold_writes = f.threshold_writes;
        assert(stage() == delivery::ready && f.threshold_writes == threshold_writes);
        auto idle = [&] {
            return stage_delivery(core, f.core.ops, nullptr, vapic, 2, false, []() noexcept { return true; });
        };
        f.fail_vmwrite = f.vmwrites + 1;
        assert(idle() == delivery::ready && f.threshold_writes == threshold_writes);
        f.primary |= UINT64_C(1) << 21;
        assert(idle() == delivery::fault); // Enabled optional field must still be checked.
        f.fail_vmread = kVmcsPrimaryControls;
        assert(idle() == delivery::fault);
        assert(core.unregister_transport() == hv_status::ok);
    }

    void event(const hv_event &ev, uint32_t payload) {
        for (unsigned step = 1; step <= 3; ++step) {
            fixture f;
            f.info = 0x80000040;
            f.fail_vmwrite = step;
            assert(!session::put_event(f.core.ops, ev));
            assert(f.info == (step == 1 ? 0x80000040u : 0u));
            assert(session::put_event(f.core.ops, ev));
            assert((f.info & 0x800000ffu) == (0x80000000u | ev.vector) && f.payload == payload);
        }
    }
}

int main() {
    delivery_checks();
    software_swap();
    hardware_swap();
    event({event_type::hw_exception, 14, true, 7, 0}, 7);
    event({event_type::sw_interrupt, 0x80, false, 0, 2}, 2);
}
