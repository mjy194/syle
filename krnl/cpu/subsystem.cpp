#include "internal.hpp"

#include "../../include/krnl/mem.hpp"
#include "../arch/x86_64/exceptions.h"
#include "../sync/spinlock.hpp"

#include <cstddef>
#include <new>

namespace krnl::cpu {

    namespace {

        enum async_state : uint8_t {
            kAsyncIdle = 0u,
            kAsyncSubmitting = 1u,
            kAsyncActive = 2u,
            kAsyncJoining = 3u,
            kAsyncQuarantined = 4u,
        };

        struct core_slot final {
            uint32_t apic_id{};
            ap_ref ap{0};  // Overwritten by register_cores() before _id > 0 is reachable; keeps g_cpu in .bss.
            alignas(worker_call) std::byte async_call_storage[sizeof(worker_call)]{};
            uint64_t async_tok{};
            uint8_t async_active{};

            worker_call &async_call() noexcept {
                return *__builtin_launder(reinterpret_cast<worker_call *>(async_call_storage));
            }
        };

        struct tlb_shootdown_state final {
            uint32_t busy{};
            uint64_t va{};
            uint64_t pages{};
            uint32_t pending{};
            uint32_t generation{};
        };

        struct cpu_runtime final {
            uint32_t total{};
            uint32_t discovered{};
            uint64_t tsc_khz{};
            uint64_t tsc_origin{};
            apic bsp_apic{};
            bsp_fn bsp_handler{};
            core_slot slots[kMaxCores]{};
            irq::stub_fn vectors[256]{};
        };

        constinit cpu_runtime g_cpu{};
        constinit tlb_shootdown_state g_tlb{};
        constinit sync::irq_spinlock<sync::lock_rank::cpu_irq> g_cpu_irq_lock{};

        uint64_t probe_tsc_khz() noexcept {
            uint32_t a = 0u, b = 0u, c = 0u, d = 0u;
            __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0u), "c"(0u));
            const uint32_t max_basic = a;
            if (max_basic >= 0x15u) {
                __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x15u), "c"(0u));
                if (a && b && c) {
                    const uint64_t khz = (static_cast<uint64_t>(c) / 1000u) * b / a;
                    if (khz >= 100000u && khz <= 10000000u)
                        return khz;
                }
            }
            if (max_basic >= 0x16u) {
                __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x16u), "c"(0u));
                const uint32_t mhz = a & 0xffffu;
                if (mhz >= 100u && mhz <= 10000u)
                    return static_cast<uint64_t>(mhz) * 1000u;
            }
            return UINT64_C(2000000);
        }

        // Pure 64-bit TSC-to-nanosecond conversion (zero __udivti3, overflow-safe).
        uint64_t tsc_to_ns(uint64_t delta, uint64_t khz) noexcept {
            const uint64_t mhz = (khz >= 1000u) ? (khz / 1000u) : 1000u;
            const uint64_t q = delta / mhz;
            const uint64_t r = delta % mhz;
            return q * 1000u + (r * 1000u) / mhz;
        }

        uint32_t effective_total() noexcept {
            const uint32_t n = __atomic_load_n(&g_cpu.total, __ATOMIC_ACQUIRE);
            return n ? n : 1u;
        }

    }  // namespace

    void register_cores(uint32_t total, const uint32_t *apic_ids, const ap_ref *ap_handles,
                        const apic &bsp_apic, uint32_t discovered) noexcept {
        const uint32_t disc = (discovered > total) ? discovered : total;
        if (total == 0u || disc > kMaxCores || !apic_ids)
            return;
        {
            sync::irq_lock_guard guard(g_cpu_irq_lock);
            g_cpu.bsp_apic = bsp_apic;
        }
        set_bsp_local_apic(bsp_apic);
        for (uint32_t i = 0u; i < disc; ++i) {
            g_cpu.slots[i].apic_id = apic_ids[i];
            g_cpu.slots[i].ap = (i > 0u && i < total && ap_handles) ? ap_handles[i - 1u] : ap_ref{};
            if (__atomic_load_n(&g_cpu.slots[i].async_active, __ATOMIC_ACQUIRE) == kAsyncIdle)
                ::new (g_cpu.slots[i].async_call_storage) worker_call{};
            __atomic_store_n(&g_cpu.slots[i].async_tok, 0u, __ATOMIC_RELEASE);
            __atomic_store_n(&g_cpu.slots[i].async_active, kAsyncIdle, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&g_cpu.discovered, disc, __ATOMIC_RELEASE);
        __atomic_store_n(&g_cpu.total, total, __ATOMIC_RELEASE);
    }

    bool tlb_shootdown(uint64_t va, size_t pages, uint32_t spins) noexcept {
        const uint32_t total = effective_total();
        if (total <= 1u)
            return true;
        const auto self = cur();
        const uint32_t self_id = self ? self.id() : kInvalidCore;

        uint32_t targets[kMaxCores]{};
        uint32_t target_cnt = 0u;
        for (uint32_t i = 0u; i < total && i < kMaxCores; ++i) {
            if (i == self_id)
                continue;
            if (i == 0u || ap_online(g_cpu.slots[i].ap))
                targets[target_cnt++] = g_cpu.slots[i].apic_id;
        }
        if (target_cnt == 0u)
            return true;

        apic sender{};
        {
            sync::irq_lock_guard guard(g_cpu_irq_lock);
            sender = g_cpu.bsp_apic;
        }
        if (!sender)
            return false;

        // Serialize concurrent shootdowns without disabling interrupts so an incoming
        // shootdown IPI from another core can still be serviced while waiting.
        while (__atomic_exchange_n(&g_tlb.busy, 1u, __ATOMIC_ACQUIRE) != 0u)
            sync::cpu_relax();

        __atomic_store_n(&g_tlb.va, va, __ATOMIC_RELAXED);
        __atomic_store_n(&g_tlb.pages, static_cast<uint64_t>(pages), __ATOMIC_RELAXED);
        __atomic_store_n(&g_tlb.pending, target_cnt, __ATOMIC_RELEASE);
        __atomic_fetch_add(&g_tlb.generation, 1u, __ATOMIC_ACQ_REL);

        uint32_t sent = 0u;
        bool send_ok = true;
        for (uint32_t i = 0u; i < target_cnt; ++i) {
            if (!apic_send(sender, targets[i], kTlbShootdownVector)) {
                send_ok = false;
                break;
            }
            ++sent;
        }
        if (sent < target_cnt)
            __atomic_fetch_sub(&g_tlb.pending, target_cnt - sent, __ATOMIC_ACQ_REL);

        const uint32_t budget = spins ? spins : 50000000u;
        bool ack_ok = false;
        for (uint32_t s = 0u; s < budget; ++s) {
            if (__atomic_load_n(&g_tlb.pending, __ATOMIC_ACQUIRE) == 0u) {
                ack_ok = true;
                break;
            }
            sync::cpu_relax();
        }
        if (!ack_ok)
            __atomic_store_n(&g_tlb.pending, 0u, __ATOMIC_RELEASE);

        __atomic_store_n(&g_tlb.busy, 0u, __ATOMIC_RELEASE);
        return send_ok && ack_ok;
    }

    void handle_tlb_shootdown_ipi() noexcept {
        const uint64_t va = __atomic_load_n(&g_tlb.va, __ATOMIC_ACQUIRE);
        const uint64_t pages = __atomic_load_n(&g_tlb.pages, __ATOMIC_ACQUIRE);
#if SYLE_KRNL_BAREMETAL
        if (va != 0u && pages > 0u && pages <= 64u) {
            for (uint64_t i = 0u; i < pages; ++i) {
                const uint64_t addr = va + i * krnl::mem::kPageSize;
                __asm__ volatile("invlpg (%0)" : : "r"(addr) : "memory");
            }
        } else {
            uint64_t cr3 = 0u;
            __asm__ volatile("mov %%cr3,%0; mov %0,%%cr3" : "=&r"(cr3) : : "memory");
        }
#else
        (void)va;
        (void)pages;
#endif
        __atomic_fetch_sub(&g_tlb.pending, 1u, __ATOMIC_ACQ_REL);
        apic local{};
        {
            sync::irq_lock_guard guard(g_cpu_irq_lock);
            local = g_cpu.bsp_apic;
        }
        if (local)
            apic_eoi(local);
    }

    void set_bsp_handler(bsp_fn fn) noexcept {
        __atomic_store_n(&g_cpu.bsp_handler, fn, __ATOMIC_RELEASE);
    }

    bool dispatch_bsp_handler(uint64_t val) noexcept {
        const auto fn = __atomic_load_n(&g_cpu.bsp_handler, __ATOMIC_ACQUIRE);
        return fn && fn(val);
    }

    bool req_bsp(uint64_t val, uint32_t spins) noexcept {
        return request_bsp(val, spins ? spins : 20000000u);
    }

    bool bsp_quarantined() noexcept {
        return bsp_work_quarantined();
    }

    uint64_t bsp_quarantined_token() noexcept {
        return bsp_work_quarantined_token();
    }

    bool ack_bsp_quarantine(uint64_t tok, bool *out_result) noexcept {
        return collect_bsp_retired(tok, out_result);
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
        const uint32_t disc = __atomic_load_n(&g_cpu.discovered, __ATOMIC_ACQUIRE);
        if (disc == 0u)
            return core{0u};
        const uint32_t id = current_id();
        for (uint32_t i = 0u; i < disc && i < kMaxCores; ++i) {
            if (g_cpu.slots[i].apic_id == id)
                return core{i};
        }
        return core{};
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

    uint64_t core::next_token() const noexcept {
        if (_id == 0u || _id >= effective_total())
            return 0u;
        return next_call_token(g_cpu.slots[_id].ap);
    }

    call_sts core::disp(task_fn fn, void *arg, prep_fn prep, void *prep_arg, uint64_t tok) const noexcept {
        if (!fn || tok == 0u || _id == 0u || _id >= effective_total())
            return call_sts::invalid;
        auto &slot = g_cpu.slots[_id];
        if (!ap_online(slot.ap))
            return call_sts::offline;
        uint8_t expected = kAsyncIdle;
        if (!__atomic_compare_exchange_n(&slot.async_active, &expected, kAsyncSubmitting, false,
                                         __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return call_sts::busy;
        if (!slot.async_call().reserve(slot.ap, fn, arg, tok)) {
            __atomic_store_n(&slot.async_active, kAsyncIdle, __ATOMIC_RELEASE);
            return call_sts::busy;
        }
        if (prep)
            prep(prep_arg);
        __atomic_store_n(&slot.async_tok, tok, __ATOMIC_RELEASE);
        slot.async_call().submit();
        __atomic_store_n(&slot.async_active, kAsyncActive, __ATOMIC_RELEASE);
        return call_sts::ok;
    }

    call_sts core::disp(task_fn fn, void *arg, uint64_t tok) const noexcept {
        return disp(fn, arg, nullptr, nullptr, tok);
    }

    call_sts core::join(bool &res, uint32_t spins) const noexcept {
        if (_id == 0u || _id >= effective_total())
            return call_sts::invalid;
        auto &slot = g_cpu.slots[_id];
        uint8_t expected = kAsyncActive;
        if (!__atomic_compare_exchange_n(&slot.async_active, &expected, kAsyncJoining, false,
                                         __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return call_sts::invalid;
        const uint32_t budget = spins ? spins : 50000000u;
        if (!slot.async_call().join(budget, res)) {
            __atomic_store_n(&slot.async_active, kAsyncQuarantined, __ATOMIC_RELEASE);
            return call_sts::timeout;
        }
        slot.async_call().release();
        __atomic_store_n(&slot.async_tok, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&slot.async_active, kAsyncIdle, __ATOMIC_RELEASE);
        return call_sts::ok;
    }

    call_sts core::call(task_fn fn, void *arg, prep_fn prep, void *prep_arg,
                        uint64_t tok, uint32_t spins) const noexcept {
        if (!fn || _id >= effective_total())
            return call_sts::invalid;
        const auto self = cur();
        if (!self)
            return call_sts::offline;
        if (_id == self.id()) {
            if (prep)
                prep(prep_arg);
            return fn(arg) ? call_sts::ok : call_sts::fault;
        }
        if (_id == 0u || tok == 0u)
            return call_sts::invalid;
        const auto &slot = g_cpu.slots[_id];
        if (!ap_online(slot.ap))
            return call_sts::offline;
        worker_call wcall;
        if (!wcall.reserve(slot.ap, fn, arg, tok))
            return call_sts::busy;
        if (prep)
            prep(prep_arg);
        wcall.submit();
        bool ok = false;
        const uint32_t budget = spins ? spins : 50000000u;
        if (!wcall.join(budget, ok))
            return call_sts::timeout;
        wcall.release();
        return ok ? call_sts::ok : call_sts::fault;
    }

    call_sts core::call(task_fn fn, void *arg, uint64_t tok, uint32_t spins) const noexcept {
        return call(fn, arg, nullptr, nullptr, tok, spins);
    }

    bool core::kick() const noexcept {
        if (_id == 0u || _id >= effective_total())
            return false;
        apic sender{};
        {
            sync::irq_lock_guard guard(g_cpu_irq_lock);
            sender = g_cpu.bsp_apic;
        }
        if (!sender)
            return false;
        const auto &slot = g_cpu.slots[_id];
        if (!ap_online(slot.ap))
            return false;
        return apic_send(sender, slot.apic_id, 0x40u);
    }

    bool core::drain(uint32_t spins) const noexcept {
        if (_id >= effective_total())
            return false;
        if (_id == 0u)
            return !bsp_work_quarantined();
        return drain_worker(g_cpu.slots[_id].ap, spins ? spins : 50000000u);
    }

    bool core::quarantined() const noexcept {
        if (_id >= effective_total())
            return false;
        if (_id == 0u)
            return bsp_work_quarantined();
        return worker_quarantined(g_cpu.slots[_id].ap);
    }

    bool core::ack_quarantine(uint64_t tok, bool *out_result) const noexcept {
        if (_id >= effective_total() || tok == 0u)
            return false;
        if (_id == 0u)
            return collect_bsp_retired(tok, out_result);
        auto &slot = g_cpu.slots[_id];
        if (!collect_retired(slot.ap, tok, out_result))
            return false;
        uint64_t expected_tok = tok;
        if (__atomic_compare_exchange_n(&slot.async_tok, &expected_tok, 0u, false,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&slot.async_active, kAsyncIdle, __ATOMIC_RELEASE);
        }
        return true;
    }

    bool core::retired(uint64_t tok) const noexcept {
        return ack_quarantine(tok, nullptr);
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

#ifdef SYLE_KERNEL
        namespace {
            uint64_t read_root() noexcept {
                uint64_t value = 0u;
                __asm__ volatile("mov %%cr3,%0" : "=r"(value));
                return value;
            }

            void write_root(uint64_t value) noexcept {
                __asm__ volatile("mov %0,%%cr3" : : "r"(value) : "memory");
            }

            sels read_selectors() noexcept {
                sels value{};
                __asm__ volatile("mov %%ds,%0; mov %%es,%1; mov %%ss,%2"
                                 : "=r"(value.ds), "=r"(value.es), "=r"(value.ss));
                return value;
            }

            void write_selectors(sels value) noexcept {
                __asm__ volatile("mov %0,%%ds; mov %1,%%es; mov %2,%%ss"
                                 :
                                 : "r"(value.ds), "r"(value.es), "r"(value.ss)
                                 : "memory");
            }
        }  // namespace
#endif

        bool enter(state &s) noexcept {
            if (s.active)
                return false;
#ifdef SYLE_KERNEL
            const uint64_t kernel_root = krnl::mem::pgt::root();
            if (!kernel_root || (kernel_root & UINT64_C(0xfff)))
                return false;

            const uint64_t caller_root = read_root();
            const sels selectors = read_selectors();
            if (!caller_root || (caller_root & UINT64_C(0xfff)) ||
                (selectors.ss != 0u && selectors.ss != 0x10u))
                return false;

            s.caller_cr3 = caller_root;
            s.krnl_cr3 = kernel_root;
            s.saved_sels = selectors;
            if (caller_root != kernel_root)
                write_root(kernel_root);
            write_selectors({0x10u, 0x10u, 0x10u});
            s.active = true;
            return true;
#else
            return false;
#endif
        }

        bool leave(state &s) noexcept {
            if (!s.active)
                return false;
#ifdef SYLE_KERNEL
            if (read_root() != s.krnl_cr3)
                return false;
            const sels selectors = read_selectors();
            if (selectors.ds != 0x10u || selectors.es != 0x10u || selectors.ss != 0x10u)
                return false;

            write_selectors(s.saved_sels);
            if (s.caller_cr3 != s.krnl_cr3)
                write_root(s.caller_cr3);
            s.active = false;
            return true;
#else
            return false;
#endif
        }

    }  // namespace ctx

    namespace irq {

        bool reg(uint8_t vec, stub_fn fn) noexcept {
            if (vec < 32u || !fn || vec == kTlbShootdownVector)
                return false;
#ifdef SYLE_KERNEL
            bool need_bind = false;
            {
                sync::irq_lock_guard guard(g_cpu_irq_lock);
                need_bind = !g_cpu.bsp_apic;
            }
            if (need_bind) {
                // Perform bind_apic() outside cpu_irq_lock so pgt_lock (3) -> cpu_irq_lock (5) order is preserved.
                const uint64_t base = apic_base();
                const bool enabled = (base & (UINT64_C(1) << 11u)) != 0u;
                const bool x2 = enabled && ((base & (UINT64_C(1) << 10u)) != 0u);
                if (enabled) {
                    const apic local = bind_apic(base & UINT64_C(0x000ffffffffff000), x2);
                    if (local) {
                        sync::irq_lock_guard guard(g_cpu_irq_lock);
                        if (!g_cpu.bsp_apic)
                            g_cpu.bsp_apic = local;
                    }
                }
            }
#endif
            sync::irq_lock_guard guard(g_cpu_irq_lock);
#ifdef SYLE_KERNEL
            if (!g_cpu.bsp_apic)
                return false;
#endif
            g_cpu.vectors[vec] = fn;
            exceptions_set_irq(vec, fn);
            return true;
        }

        bool unreg(uint8_t vec) noexcept {
            if (vec < 32u || vec == kTlbShootdownVector)
                return false;
            sync::irq_lock_guard guard(g_cpu_irq_lock);
            if (!g_cpu.vectors[vec])
                return false;
            g_cpu.vectors[vec] = nullptr;
            exceptions_set_irq(vec, nullptr);
            return true;
        }

        void eoi() noexcept {
            apic local{};
            {
                sync::irq_lock_guard guard(g_cpu_irq_lock);
                local = g_cpu.bsp_apic;
            }
            if (local)
                apic_eoi(local);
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

        uint64_t origin() noexcept {
            uint64_t orig = __atomic_load_n(&g_cpu.tsc_origin, __ATOMIC_ACQUIRE);
            if (orig != 0u)
                return orig;
            const uint64_t now = tsc();
            const uint64_t seed = now ? now : 1u;
            uint64_t expected = 0u;
            if (__atomic_compare_exchange_n(&g_cpu.tsc_origin, &expected, seed, false,
                                            __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                return seed;
            return expected;
        }

        uint64_t now_ns() noexcept {
            const uint64_t khz = tsc_khz();
            const uint64_t now = tsc();
            const uint64_t orig = origin();
            const uint64_t delta = (now >= orig) ? (now - orig) : 0u;
            return tsc_to_ns(delta, khz);
        }

    }  // namespace tmr

}  // namespace krnl::cpu

extern "C" {

bool krnl_cpu_tlb_shootdown(uint64_t va, size_t pages) noexcept {
    return krnl::cpu::tlb_shootdown(va, pages, 0u);
}

void krnl_cpu_tlb_ipi_handle(void) noexcept {
    krnl::cpu::handle_tlb_shootdown_ipi();
}

}  // extern "C"
