#include "internal.hpp"

#include "../../include/syle/host_context.h"
#include "../../include/syle/host_interrupt.h"

namespace krnl::cpu {

    namespace {

        struct core_slot final {
            uint32_t apic_id{};
            ap_ref ap{};
            worker_call async_call{};
            bool async_active{};
        };

        struct cpu_runtime final {
            uint32_t total{};
            uint64_t tsc_khz{};
            uint64_t tsc_origin{};
            apic bsp_apic{};
            core_slot slots[kMaxCores]{};
            irq::stub_fn vectors[256]{};
        };

        constinit cpu_runtime g_cpu{};

        uint64_t probe_tsc_khz() noexcept {
            uint32_t a = 0u, b = 0u, c = 0u, d = 0u;
            __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0u), "c"(0u));
            const uint32_t max_basic = a;
            if (max_basic >= 0x15u) {
                __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x15u), "c"(0u));
                if (a && b && c)
                    return (static_cast<uint64_t>(c) * b) / (static_cast<uint64_t>(a) * 1000u);
            }
            if (max_basic >= 0x16u) {
                __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x16u), "c"(0u));
                if (a & 0xffffu)
                    return static_cast<uint64_t>(a & 0xffffu) * 1000u;
            }
            return UINT64_C(2000000);
        }

        uint32_t effective_total() noexcept {
            return g_cpu.total ? g_cpu.total : 1u;
        }

    }  // namespace

    void register_cores(uint32_t total, const uint32_t *apic_ids, const ap_ref *ap_handles,
                        const apic &bsp_apic) noexcept {
        if (total == 0u || total > kMaxCores || !apic_ids)
            return;
        g_cpu.total = total;
        g_cpu.bsp_apic = bsp_apic;
        for (uint32_t i = 0u; i < total; ++i) {
            g_cpu.slots[i].apic_id = apic_ids[i];
            g_cpu.slots[i].ap = (i > 0u && ap_handles) ? ap_handles[i - 1u] : ap_ref{};
            g_cpu.slots[i].async_active = false;
        }
    }

    uint32_t cnt() noexcept {
        return effective_total();
    }

    core bsp() noexcept {
        return core{0u};
    }

    core at(uint32_t idx) noexcept {
        return idx < effective_total() ? core{idx} : core{};
    }

    core cur() noexcept {
        const uint32_t n = effective_total();
        if (n <= 1u)
            return core{0u};
        const uint32_t id = current_id();
        for (uint32_t i = 0u; i < n; ++i) {
            if (g_cpu.slots[i].apic_id == id)
                return core{i};
        }
        return core{0u};
    }

    caps_info caps() noexcept {
        caps_info out{};
        uint32_t a = 0u, b = 0u, c = 0u, d = 0u;
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1u), "c"(0u));
        out.x2apic = (c & (1u << 21u)) != 0u;
        out.vmx = (c & (1u << 5u)) != 0u;
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000u), "c"(0u));
        const uint32_t max_ext = a;
        if (max_ext >= 0x80000001u) {
            __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000001u), "c"(0u));
            out.svm = (c & (1u << 2u)) != 0u;
        }
        if (max_ext >= 0x80000007u) {
            __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000007u), "c"(0u));
            out.inv_tsc = (d & (1u << 8u)) != 0u;
        }
        if (max_ext >= 0x80000008u) {
            __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000008u), "c"(0u));
            out.phys_bits = static_cast<uint8_t>(a & 0xffu);
        }
        return out;
    }

    volatile uint64_t *fault_slot() noexcept {
        return smp_cpu_vmx_fault_slot();
    }

    bool core::on() const noexcept {
        if (_id >= effective_total())
            return false;
        if (_id == 0u)
            return true;
        return ap_online(g_cpu.slots[_id].ap);
    }

    uint32_t core::apic_id() const noexcept {
        if (_id >= effective_total())
            return UINT32_MAX;
        if (g_cpu.total == 0u && _id == 0u)
            return current_id();
        return g_cpu.slots[_id].apic_id;
    }

    uint32_t core::smt() const noexcept {
        if (_id >= effective_total())
            return 0u;
        return apic_id() & 1u;
    }

    call_sts core::disp(task_fn fn, void *arg, uint64_t tok) const noexcept {
        if (!fn || _id == 0u || _id >= effective_total())
            return call_sts::invalid;
        auto &slot = g_cpu.slots[_id];
        if (!ap_online(slot.ap))
            return call_sts::offline;
        if (slot.async_active)
            return call_sts::busy;
        if (!slot.async_call.reserve(slot.ap, fn, arg, tok))
            return call_sts::busy;
        slot.async_active = true;
        slot.async_call.submit();
        return call_sts::ok;
    }

    call_sts core::join(bool &res, uint32_t spins) const noexcept {
        if (_id == 0u || _id >= effective_total())
            return call_sts::invalid;
        auto &slot = g_cpu.slots[_id];
        if (!slot.async_active)
            return call_sts::invalid;
        const uint32_t budget = spins ? spins : 50000000u;
        if (!slot.async_call.join(budget, res)) {
            slot.async_active = false;
            return call_sts::timeout;
        }
        slot.async_call.release();
        slot.async_active = false;
        return call_sts::ok;
    }

    call_sts core::call(task_fn fn, void *arg, uint64_t tok, uint32_t spins) const noexcept {
        if (!fn || _id >= effective_total())
            return call_sts::invalid;
        if (_id == cur().id()) {
            return fn(arg) ? call_sts::ok : call_sts::fault;
        }
        if (_id == 0u)
            return call_sts::invalid;
        const auto d = disp(fn, arg, tok);
        if (d != call_sts::ok)
            return d;
        bool ok = false;
        const auto j = join(ok, spins);
        if (j != call_sts::ok)
            return j;
        return ok ? call_sts::ok : call_sts::fault;
    }

    bool core::kick() const noexcept {
        if (_id == 0u || _id >= effective_total() || !g_cpu.bsp_apic)
            return false;
        const auto &slot = g_cpu.slots[_id];
        if (!ap_online(slot.ap))
            return false;
        return apic_send(g_cpu.bsp_apic, slot.apic_id, 0x40u);
    }

    bool core::drain(uint32_t spins) const noexcept {
        if (_id >= effective_total())
            return false;
        if (_id == 0u)
            return true;
        return drain_worker(g_cpu.slots[_id].ap, spins ? spins : 50000000u);
    }

    bool core::retired(uint64_t tok) const noexcept {
        if (_id == 0u || _id >= effective_total() || tok == 0u)
            return false;
        return collect_retired(g_cpu.slots[_id].ap, tok);
    }

    bool core::fault(fault_info &out) const noexcept {
        if (_id == 0u || _id >= effective_total())
            return false;
        ap_fault raw{};
        if (!read_ap_fault(g_cpu.slots[_id].ap, raw))
            return false;
        out = {raw.vector, raw.error, raw.rip, raw.cr2};
        return true;
    }

    namespace ctx {

        bool enter(state &s) noexcept {
            if (s.active)
                return false;
            host_context hc{};
            if (!host_context_enter(&hc))
                return false;
            s.caller_cr3 = hc.caller_root;
            s.krnl_cr3 = hc.kernel_root;
            s.saved_sels = {hc.selectors.ds, hc.selectors.es, hc.selectors.ss};
            s.active = true;
            return true;
        }

        bool leave(state &s) noexcept {
            if (!s.active)
                return false;
            host_context hc{};
            hc.caller_root = s.caller_cr3;
            hc.kernel_root = s.krnl_cr3;
            hc.selectors = {s.saved_sels.ds, s.saved_sels.es, s.saved_sels.ss};
            hc.entered = true;
            if (!host_context_leave(&hc))
                return false;
            s.active = false;
            return true;
        }

    }  // namespace ctx

    namespace irq {

        bool reg(uint8_t vec, stub_fn fn) noexcept {
            if (vec < 32u || !fn)
                return false;
            g_cpu.vectors[vec] = fn;
            exceptions_set_irq(vec, fn);
            return true;
        }

        bool unreg(uint8_t vec) noexcept {
            if (vec < 32u || !g_cpu.vectors[vec])
                return false;
            g_cpu.vectors[vec] = nullptr;
            exceptions_set_irq(vec, nullptr);
            return true;
        }

        void eoi() noexcept {
            if (g_cpu.bsp_apic)
                apic_eoi(g_cpu.bsp_apic);
        }

    }  // namespace irq

    namespace tmr {

        uint64_t tsc() noexcept {
            uint32_t lo = 0u, hi = 0u;
            __asm__ volatile("lfence; rdtsc" : "=a"(lo), "=d"(hi) : : "memory");
            return (static_cast<uint64_t>(hi) << 32u) | lo;
        }

        uint64_t tsc_khz() noexcept {
            uint64_t khz = __atomic_load_n(&g_cpu.tsc_khz, __ATOMIC_ACQUIRE);
            if (khz != 0u)
                return khz;
            const uint64_t probed = probe_tsc_khz();
            uint64_t expected = 0u;
            if (__atomic_compare_exchange_n(&g_cpu.tsc_khz, &expected, probed, false,
                                            __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                return probed;
            return expected;
        }

        uint64_t now_ns() noexcept {
            const uint64_t now = tsc();
            uint64_t origin = __atomic_load_n(&g_cpu.tsc_origin, __ATOMIC_ACQUIRE);
            if (origin == 0u) {
                const uint64_t seed = now ? now : 1u;
                uint64_t expected = 0u;
                if (__atomic_compare_exchange_n(&g_cpu.tsc_origin, &expected, seed, false,
                                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                    origin = seed;
                else
                    origin = expected;
            }
            const uint64_t khz = tsc_khz();
            const uint64_t delta = (now >= origin) ? (now - origin) : 0u;
            return static_cast<uint64_t>((static_cast<unsigned __int128>(delta) * 1000000u) / khz);
        }

    }  // namespace tmr

}  // namespace krnl::cpu
