#include "vmx_native.hpp"

#include <cstddef>

extern "C" bool syle_vmx_enter_raw(syle::vmx::native_entry_ctx *ctx) noexcept;

namespace syle::vmx {

    static_assert(offsetof(native_entry_ctx, gpr) == 0u, "vmx_entry.S gpr offset mismatch");
    static_assert(offsetof(native_entry_ctx, cr2) == 120u, "vmx_entry.S cr2 offset mismatch");
    static_assert(offsetof(native_entry_ctx, host_cr2) == 128u, "vmx_entry.S host_cr2 offset mismatch");
    static_assert(offsetof(native_entry_ctx, resume) == 136u, "vmx_entry.S resume offset mismatch");
    static_assert(offsetof(native_entry_ctx, status) == 140u, "vmx_entry.S status offset mismatch");
    static_assert(offsetof(native_entry_ctx, host_gdtr) == 144u, "vmx_entry.S host_gdtr offset mismatch");
    static_assert(offsetof(native_entry_ctx, host_idtr) == 154u, "vmx_entry.S host_idtr offset mismatch");

    namespace {

        struct [[gnu::packed]] desc_table_reg {
                uint16_t limit{};
                uint64_t base{};
        };

        bool in_ring0_cli() noexcept {
            uint16_t cs = 0;
            uint64_t flags = 0;
            __asm__ volatile("mov %%cs,%0" : "=r"(cs));
            __asm__ volatile("pushfq; pop %0" : "=r"(flags));
            return (cs & 3u) == 0u && (flags & (1ull << 9)) == 0u;
        }

        void cpuid_ex(uint32_t leaf, uint32_t sub, uint32_t &a, uint32_t &b, uint32_t &c, uint32_t &d) noexcept {
            __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(leaf), "c"(sub) : "memory");
        }

        bool has_intel_vmx(unsigned &out_phys_bits) noexcept {
            uint32_t a = 0, b = 0, c = 0, d = 0;
            cpuid_ex(0u, 0u, a, b, c, d);
            if (b != 0x756e6547u || d != 0x49656e69u || c != 0x6c65746eu)
                return false;
            cpuid_ex(1u, 0u, a, b, c, d);
            if ((c & (1u << 5)) == 0u)
                return false;
            cpuid_ex(0x80000000u, 0u, a, b, c, d);
            out_phys_bits = 36u;
            if (a >= 0x80000008u) {
                cpuid_ex(0x80000008u, 0u, a, b, c, d);
                const unsigned bits = a & 0xffu;
                if (bits >= 36u && bits <= 52u)
                    out_phys_bits = bits;
            }
            return true;
        }

        uint64_t rdmsr_raw(uint32_t msr) noexcept {
            uint32_t lo = 0, hi = 0;
            __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr) : "memory");
            return (static_cast<uint64_t>(hi) << 32) | lo;
        }

        void wrmsr_raw(uint32_t msr, uint64_t val) noexcept {
            const uint32_t lo = static_cast<uint32_t>(val);
            const uint32_t hi = static_cast<uint32_t>(val >> 32);
            __asm__ volatile("wrmsr" : : "c"(msr), "a"(lo), "d"(hi) : "memory");
        }

        bool decode_tss_descriptor(const uint8_t *gdt, uint16_t gdt_limit, uint16_t sel, uint32_t &ar, uint32_t &lim,
                                   uint64_t &base) noexcept {
            if (!gdt || !sel || (sel & 7u) || static_cast<uint32_t>(sel) + 15u > gdt_limit)
                return false;
            uint64_t lo = 0, hi = 0;
            __builtin_memcpy(&lo, gdt + sel, sizeof(lo));
            __builtin_memcpy(&hi, gdt + sel + 8u, sizeof(hi));
            if (hi >> 32)
                return false;
            ar = static_cast<uint32_t>(((lo >> 40) & 0xffu) | ((lo >> 40) & 0xf000u));
            lim = static_cast<uint32_t>((lo & 0xffffu) | ((lo >> 32) & 0xf0000u));
            if (ar & 0x8000u)
                lim = (lim << 12) | 0xfffu;
            base = ((lo >> 16) & 0xffffffu) | ((lo >> 32) & UINT64_C(0xff000000)) | (hi << 32);
            return true;
        }

        bool hw_capture(void *, lvh_host *h) noexcept {
            if (!h || !in_ring0_cli())
                return false;
            *h = {};
            __asm__ volatile("mov %%cr0,%0" : "=r"(h->cr0));
            __asm__ volatile("mov %%cr3,%0" : "=r"(h->cr3));
            __asm__ volatile("mov %%cr4,%0" : "=r"(h->cr4));
            __asm__ volatile("pushfq; pop %0" : "=r"(h->flags));
            __asm__ volatile("mov %%es,%0" : "=r"(h->es));
            __asm__ volatile("mov %%cs,%0" : "=r"(h->cs));
            __asm__ volatile("mov %%ss,%0" : "=r"(h->ss));
            __asm__ volatile("mov %%ds,%0" : "=r"(h->ds));
            __asm__ volatile("mov %%fs,%0" : "=r"(h->fs));
            __asm__ volatile("mov %%gs,%0" : "=r"(h->gs));
            __asm__ volatile("str %0" : "=r"(h->tr));
            desc_table_reg gdtr{}, idtr{};
            __asm__ volatile("sgdt %0" : "=m"(gdtr));
            __asm__ volatile("sidt %0" : "=m"(idtr));
            h->gdt_base = gdtr.base;
            h->gdt_limit = gdtr.limit;
            h->idt_base = idtr.base;
            h->idt_limit = idtr.limit;
            if (!decode_tss_descriptor(reinterpret_cast<const uint8_t *>(gdtr.base), gdtr.limit, h->tr, h->tr_access,
                                       h->tr_limit, h->tr_base))
                return false;
            h->fs_base = rdmsr_raw(0xc0000100u);
            h->gs_base = rdmsr_raw(0xc0000101u);
            h->pat = rdmsr_raw(0x277u);
            h->efer = rdmsr_raw(0xc0000080u);
            h->sysenter_cs = static_cast<uint32_t>(rdmsr_raw(0x174u));
            h->sysenter_esp = rdmsr_raw(0x175u);
            h->sysenter_eip = rdmsr_raw(0x176u);
            h->debugctl = rdmsr_raw(0x1d9u);
            __asm__ volatile("mov %%dr7,%0" : "=r"(h->dr7));
            return true;
        }

        bool hw_read_msr(void *, uint32_t msr, uint64_t *out) noexcept {
            if (!out || !in_ring0_cli())
                return false;
            *out = rdmsr_raw(msr);
            return true;
        }

        bool hw_write_msr(void *, uint32_t msr, uint64_t val) noexcept {
            if (!in_ring0_cli())
                return false;
            wrmsr_raw(msr, val);
            return true;
        }

        bool hw_vmxon(void *, uint64_t pa) noexcept {
            if (!in_ring0_cli() || (pa & 0xfffu) != 0u)
                return false;
            uint64_t cr4 = 0;
            __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
            if ((cr4 & (1ull << 13)) == 0u) {
                cr4 |= (1ull << 13);
                __asm__ volatile("mov %0,%%cr4" : : "r"(cr4) : "memory");
            }
            uint8_t err = 0;
            __asm__ volatile("vmxon %1; setbe %0" : "=rm"(err) : "m"(pa) : "cc", "memory");
            return err == 0u;
        }

        bool hw_vmclear(void *ctx, uint64_t pa) noexcept {
            if (!in_ring0_cli() || (pa & 0xfffu) != 0u)
                return false;
            uint8_t err = 0;
            __asm__ volatile("vmclear %1; setbe %0" : "=rm"(err) : "m"(pa) : "cc", "memory");
            if (err == 0u && ctx) {
                auto *cur = static_cast<uint64_t *>(ctx);
                if (*cur == pa)
                    *cur = 0u;
            }
            return err == 0u;
        }

        bool hw_vmptrld(void *ctx, uint64_t pa) noexcept {
            if (!in_ring0_cli() || (pa & 0xfffu) != 0u)
                return false;
            uint8_t err = 0;
            __asm__ volatile("vmptrld %1; setbe %0" : "=rm"(err) : "m"(pa) : "cc", "memory");
            if (err == 0u && ctx)
                *static_cast<uint64_t *>(ctx) = pa;
            return err == 0u;
        }

        bool hw_vmwrite(void *, uint32_t field, uint64_t val) noexcept {
            if (!in_ring0_cli())
                return false;
            uint8_t err = 0;
            const uint64_t f = field;
            __asm__ volatile("vmwrite %2,%1; setbe %0" : "=rm"(err) : "r"(f), "r"(val) : "cc", "memory");
            return err == 0u;
        }

        bool hw_vmread(void *, uint32_t field, uint64_t *out) noexcept {
            if (!out || !in_ring0_cli())
                return false;
            uint8_t err = 0;
            uint64_t val = 0;
            const uint64_t f = field;
            __asm__ volatile("vmread %2,%1; setbe %0" : "=rm"(err), "=r"(val) : "r"(f) : "cc", "memory");
            if (err != 0u)
                return false;
            *out = val;
            return true;
        }

        bool hw_invept(void *, uint64_t eptp) noexcept {
            if (!in_ring0_cli())
                return false;
            struct {
                    uint64_t eptp;
                    uint64_t reserved;
            } desc{eptp, 0u};
            const uint64_t type = eptp ? 1u : 2u;
            uint8_t err = 0;
            __asm__ volatile("invept %2,%1; setbe %0" : "=rm"(err) : "r"(type), "m"(desc) : "cc", "memory");
            return err == 0u;
        }

        bool hw_vmxoff(void *ctx) noexcept {
            if (!in_ring0_cli())
                return false;
            uint8_t err = 0;
            __asm__ volatile("vmxoff; setbe %0" : "=rm"(err) : : "cc", "memory");
            if (err == 0u && ctx)
                *static_cast<uint64_t *>(ctx) = 0u;
            return err == 0u;
        }

        uint64_t hw_current_vmcs(void *ctx) noexcept {
            return ctx ? *static_cast<const uint64_t *>(ctx) : 0u;
        }

        bool hw_switch_vmcs(void *ctx, uint64_t, uint64_t to_pa) noexcept {
            if (!to_pa)
                return true;
            return hw_vmptrld(ctx, to_pa);
        }

        bool hw_xstate_save(void *, hv_xstate *out) noexcept {
            if (!out || !in_ring0_cli())
                return false;
            uint64_t cr0 = 0, cr4 = 0;
            __asm__ volatile("mov %%cr0,%0" : "=r"(cr0));
            __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
            out->layout_version = kHvXstateLayoutV1;
            out->reserved = 0u;
            out->supported_mask = kHvXstateCapXcr0 | kHvXstateCapFxsave;
            out->xss = 0u;
            out->xstate_bv = kHvXstateLegacyBvMask;
            if ((cr4 & (1ull << 18)) != 0u) {
                uint32_t lo = 0, hi = 0;
                __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0u) : "memory");
                out->xcr0 = (static_cast<uint64_t>(hi) << 32) | lo;
            } else {
                out->xcr0 = 1u;
            }
            if ((cr0 & ((1ull << 2) | (1ull << 3))) == 0u) {
                __asm__ volatile("fxsave64 %0" : "=m"(out->fxsave) : : "memory");
            }
            return true;
        }

        bool hw_xstate_load(void *, const hv_xstate *in, bool) noexcept {
            if (!in || !in_ring0_cli())
                return false;
            uint64_t cr0 = 0, cr4 = 0;
            __asm__ volatile("mov %%cr0,%0" : "=r"(cr0));
            __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
            if ((cr4 & (1ull << 18)) != 0u && (in->xcr0 & 1u) != 0u) {
                const uint32_t lo = static_cast<uint32_t>(in->xcr0);
                const uint32_t hi = static_cast<uint32_t>(in->xcr0 >> 32);
                __asm__ volatile("xsetbv" : : "c"(0u), "a"(lo), "d"(hi) : "memory");
            }
            if ((cr0 & ((1ull << 2) | (1ull << 3))) == 0u) {
                __asm__ volatile("fxrstor64 %0" : : "m"(in->fxsave) : "memory");
            }
            return true;
        }

        bool hw_enter_native(void *native_ctx) noexcept {
            if (!native_ctx || !in_ring0_cli())
                return false;
            return syle_vmx_enter_raw(static_cast<native_entry_ctx *>(native_ctx));
        }

        constinit native_pcpu g_native_pcpus[kHvMaxPcpus]{};

    }  // namespace

    hv_status native_pcpu::open(uint32_t pcpu_id, const sg_memory_ops &mem_ops) noexcept {
        if (_opened)
            return hv_status::busy;
        if (!mem_ops.allocate || !mem_ops.release || !mem_ops.map)
            return hv_status::invalid_arg;
        unsigned phys_bits = 0;
        if (!in_ring0_cli() || !has_intel_vmx(phys_bits))
            return hv_status::unsupported;

        _session = {};
        _entry = {};
        _current_vmcs = 0u;
        _pcpu_id = pcpu_id;

        _ops = {};
        _ops.context = &_current_vmcs;
        _ops.memory = mem_ops;
        _ops.physical_bits = phys_bits;
        _ops.intel_vmx = true;
        _ops.capture = &hw_capture;
        _ops.read_msr = &hw_read_msr;
        _ops.vmxon = &hw_vmxon;
        _ops.vmclear = &hw_vmclear;
        _ops.vmptrld = &hw_vmptrld;
        _ops.vmwrite = &hw_vmwrite;
        _ops.invept = &hw_invept;
        _ops.vmxoff = &hw_vmxoff;

        backend::pcpu_transport tr{};
        tr.session = &_session;
        tr.ops = &_ops;
        tr.run_ctx = &_current_vmcs;
        tr.vmread = &hw_vmread;
        tr.enter = nullptr;
        tr.xstate_cap_mask = kHvXstateCapXcr0 | kHvXstateCapFxsave;
        tr.enter_native = &hw_enter_native;
        tr.current_vmcs = &hw_current_vmcs;
        tr.switch_vmcs = &hw_switch_vmcs;
        tr.xstate_save = &hw_xstate_save;
        tr.xstate_load = &hw_xstate_load;
        tr.read_msr = &hw_read_msr;
        tr.write_msr = &hw_write_msr;

        uint64_t cr4 = 0;
        __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
        _vmxe_enabled_by_us = (cr4 & (1ull << 13)) == 0u;
        if (_vmxe_enabled_by_us) {
            cr4 |= (1ull << 13);
            __asm__ volatile("mov %0,%%cr4" : : "r"(cr4) : "memory");
        }

        const auto st = backend::open_pcpu(pcpu_id, tr);
        if (st != hv_status::ok) {
            if (_vmxe_enabled_by_us) {
                uint64_t cur_cr4 = 0;
                __asm__ volatile("mov %%cr4,%0" : "=r"(cur_cr4));
                cur_cr4 &= ~(1ull << 13);
                __asm__ volatile("mov %0,%%cr4" : : "r"(cur_cr4) : "memory");
                _vmxe_enabled_by_us = false;
            }
            return st;
        }
        _opened = true;
        return hv_status::ok;
    }

    hv_status native_pcpu::close() noexcept {
        if (!_opened)
            return hv_status::ok;
        const auto st = backend::close_pcpu(_pcpu_id);
        if (st != hv_status::ok)
            return st;
        if (_vmxe_enabled_by_us) {
            uint64_t cur_cr4 = 0;
            __asm__ volatile("mov %%cr4,%0" : "=r"(cur_cr4));
            cur_cr4 &= ~(1ull << 13);
            __asm__ volatile("mov %0,%%cr4" : : "r"(cur_cr4) : "memory");
            _vmxe_enabled_by_us = false;
        }
        _opened = false;
        _current_vmcs = 0u;
        return hv_status::ok;
    }

    bool native_pcpu::invept(uint64_t eptp) const noexcept {
        if (!active())
            return false;
        return hw_invept(nullptr, eptp);
    }

    native_pcpu &bsp_native_pcpu() noexcept {
        return g_native_pcpus[0];
    }

    native_pcpu *native_pcpu_at(uint32_t pcpu_id) noexcept {
        if (pcpu_id >= kHvMaxPcpus)
            return nullptr;
        return &g_native_pcpus[pcpu_id];
    }


    hv_status backend::open_native_pcpu(uint32_t pcpu_id, const native_mem_ops &mem_ops) noexcept {
        auto *np = native_pcpu_at(pcpu_id);
        if (!np)
            return hv_status::invalid_arg;
        const sg_memory_ops sg_ops{
            mem_ops.context, mem_ops.alloc_page, mem_ops.free_page, mem_ops.map_page, mem_ops.map_page_rw};
        return np->active() ? hv_status::ok : np->open(pcpu_id, sg_ops);
    }

    hv_status backend::close_native_pcpu(uint32_t pcpu_id) noexcept {
        auto *np = native_pcpu_at(pcpu_id);
        return np ? np->close() : hv_status::ok;
    }

    bool backend::native_pcpu_active(uint32_t pcpu_id) noexcept {
        auto *np = native_pcpu_at(pcpu_id);
        return np && np->active();
    }

    bool backend::invept_native_pcpu(uint32_t pcpu_id, uint64_t eptp) noexcept {
        auto *np = native_pcpu_at(pcpu_id);
        return (!np || !np->active()) ? true : np->invept(eptp);
    }

    void backend::bind_native_entry_area(hvcpu &hw, void *storage, size_t bytes) noexcept {
        static_assert(sizeof(native_entry_ctx) <= backend::kNativeEntryCtxBytes,
                      "kNativeEntryCtxBytes too small for native_entry_ctx");
        if (!storage || bytes < sizeof(native_entry_ctx))
            return;
        auto *raw = static_cast<uint8_t *>(storage);
        for (size_t i = 0; i < sizeof(native_entry_ctx); ++i)
            raw[i] = 0u;
        auto *nctx = reinterpret_cast<native_entry_ctx *>(storage);
        hw.on_native_bound(nctx, nctx->gpr, &nctx->resume);
    }

}  // namespace syle::vmx
