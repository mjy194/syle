#include "vcpu_internal.hpp"

#include "hw/locking.hpp"

namespace syle {

    namespace {

        exit_reason to_exit_reason(uint64_t raw_reason) noexcept {
            const uint32_t basic = static_cast<uint32_t>(raw_reason & 0xffffu);
            switch (basic) {
                case 0u: return exit_reason::exception;
                case 1u: return exit_reason::ext_irq;
                case 2u: return exit_reason::triple_fault;
                case 7u: return exit_reason::irq_window;
                case 8u: return exit_reason::nmi_window;
                case 10u: return exit_reason::cpuid;
                case 12u: return exit_reason::hlt;
                case 19u:
                case 20u:
                case 21u:
                case 22u:
                case 23u:
                case 24u:
                case 25u:
                case 26u:
                case 27u:
                case 50u:
                case 53u:
                    return exit_reason::nested;
                case 28u: return exit_reason::cr_access;
                case 30u: return exit_reason::io;
                case 31u: return exit_reason::msr_read;
                case 32u: return exit_reason::msr_write;
                case 40u: return exit_reason::pause;
                case 41u: return exit_reason::machine_check;
                case 43u: return exit_reason::tpr_below_threshold;
                case 44u: return exit_reason::apic_access;
                case 45u: return exit_reason::virtualized_eoi;
                case 48u:
                case 49u:
                    return exit_reason::ept_npt_violation;
                case 52u: return exit_reason::preemption_timer;
                default:
                    return exit_reason::unknown;
            }
        }

        /* Intel SDM Vol. 3C Table 28-7. A successful VMREAD does not make a
         * GLA semantically valid. Select only ordinary final translations
         * with one data direction and no EPT permission bits. This metadata
         * is not an operand decoder or a device/region authorization. */
        hv_translated_data_kind translated_ept_data(const hv_exit &ex) noexcept {
            constexpr uint32_t required = kHvExitValidQual | kHvExitValidGuestLinear |
                                          kHvExitValidGuestPhys | kHvExitValidIdtVecInfo;
            constexpr uint32_t event_delivering = UINT32_C(1) << 31;
            constexpr uint64_t translated = (UINT64_C(1) << 7) | (UINT64_C(1) << 8);
            constexpr uint64_t linear_attributes = UINT64_C(0x7) << 9; // Optional, never used as proof.
            constexpr uint64_t read = 1u, write = 2u, access = 7u;
            constexpr uint64_t inspected = translated | linear_attributes | access;

            if (ex.raw_reason != 48u || (ex.valid_fields & required) != required ||
                (ex.valid_fields & kHvExitValidVmentryRejected) || (ex.idt_vec_info & event_delivering) ||
                (ex.qual & translated) != translated || (ex.qual & ~inspected))
                return hv_translated_data_kind::none;
            const auto direction = ex.qual & access;
            if (direction == read)
                return hv_translated_data_kind::read;
            if (direction == write)
                return hv_translated_data_kind::write;
            return hv_translated_data_kind::none;
        }

    }  // namespace

    namespace vmx {

        namespace {
            constexpr size_t kMaxTrackedVmcsPages = 256u;
            constinit uint64_t g_owned_vmcs_pages[kMaxTrackedVmcsPages]{};

            void track_owned_vmcs_page(uint64_t pa) noexcept {
                if (pa == 0)
                    return;
                for (size_t i = 0; i < kMaxTrackedVmcsPages; ++i) {
                    uint64_t expected = 0;
                    if (__atomic_compare_exchange_n(&g_owned_vmcs_pages[i], &expected, pa, false,
                                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                        return;
                }
            }

            void untrack_owned_vmcs_page(uint64_t pa) noexcept {
                if (pa == 0)
                    return;
                for (size_t i = 0; i < kMaxTrackedVmcsPages; ++i) {
                    if (__atomic_load_n(&g_owned_vmcs_pages[i], __ATOMIC_ACQUIRE) == pa) {
                        __atomic_store_n(&g_owned_vmcs_pages[i], UINT64_C(0), __ATOMIC_RELEASE);
                        return;
                    }
                }
            }

        }  // namespace

        namespace {
            constexpr uint32_t kManagedControlsOnlyPrimaryMask =
                (UINT32_C(1) << 7) | (UINT32_C(1) << 15) | (UINT32_C(1) << 16) |
                (UINT32_C(1) << 24) | (UINT32_C(1) << 28);
            constexpr uint32_t kManagedPrimaryControlMask = (UINT32_C(1) << 2) | kManagedControlsOnlyPrimaryMask;
            constexpr uint32_t kManagedSecondaryControlMask = UINT32_C(1) << 0;

            void apply_controls_only(uint32_t &primary, uint32_t &secondary, const hv_cpu_controls &ctrl) noexcept {
                primary &= ~kManagedControlsOnlyPrimaryMask;
                primary |= UINT32_C(1) << 31;  // Activate secondary controls
                if (ctrl.intercept_hlt)
                    primary |= UINT32_C(1) << 7;
                if (ctrl.intercept_cr3)
                    primary |= (UINT32_C(1) << 15) | (UINT32_C(1) << 16);
                if (ctrl.intercept_io)
                    primary |= UINT32_C(1) << 24;
                /* Bit 28 (Use MSR bitmaps) is enabled only when a valid 4 KiB MSR bitmap PA is wired
                 * (see write_controls_to_vmcs). Leaving bit 28 clear intercepts all RDMSR/WRMSR per SDM. */
                secondary &= ~kManagedSecondaryControlMask;
                secondary |= UINT32_C(1) << 1;  // Enable EPT
                /* Secondary bit 0 (Virtualize APIC accesses) requires a valid 4 KiB APIC-access
                 * address in VMCS field 0x2014, which is not yet wired. Keep it cleared. */
            }

            void apply_managed_controls(uint32_t &primary, uint32_t &secondary, const hv_cpu_controls &ctrl,
                                        bool irq_window) noexcept {
                primary &= ~kManagedPrimaryControlMask;
                if (irq_window)
                    primary |= UINT32_C(1) << 2;
                apply_controls_only(primary, secondary, ctrl);
            }
        }  // namespace

            bool vmcs_codec::vmcs_write(const lvh_ops &ops, uint32_t field, uint64_t val) noexcept {
                return ops.vmwrite && ops.vmwrite(ops.context, field, val);
            }

            bool vmcs_codec::write_seg(const lvh_ops &ops, uint32_t sel_f, uint32_t base_f, uint32_t lim_f, uint32_t ar_f,
                           const hv_seg &s) noexcept {
                return vmcs_codec::vmcs_write(ops, sel_f, s.selector) && vmcs_codec::vmcs_write(ops, base_f, s.base) &&
                       vmcs_codec::vmcs_write(ops, lim_f, s.limit) && vmcs_codec::vmcs_write(ops, ar_f, s.attr);
            }

            bool vmcs_codec::write_regs_to_vmcs(const lvh_ops &ops, const hv_gprs &g) noexcept {
                return vmcs_codec::vmcs_write(ops, kVmcsGuestRip, g.rip) && vmcs_codec::vmcs_write(ops, kVmcsGuestRsp, g.rsp) &&
                       vmcs_codec::vmcs_write(ops, kVmcsGuestRflags, g.rflags);
            }

            bool vmcs_codec::write_sregs_to_vmcs(const lvh_ops &ops, const hv_sregs &s) noexcept {
                uint64_t eff_cr0 = s.cr0;
                uint64_t eff_cr4 = s.cr4;
                if (!ops.read_msr)
                    return false;
                uint64_t cr0_f0 = 0u, cr0_f1 = 0u;
                uint64_t cr4_f0 = 0u, cr4_f1 = 0u;
                if (!ops.read_msr(ops.context, 0x486u, &cr0_f0) || !ops.read_msr(ops.context, 0x487u, &cr0_f1) ||
                    !ops.read_msr(ops.context, 0x488u, &cr4_f0) || !ops.read_msr(ops.context, 0x489u, &cr4_f1))
                    return false;
                eff_cr0 |= (cr0_f0 & ~(UINT64_C(1) | (UINT64_C(1) << 31)));
                eff_cr4 |= cr4_f0;
                if ((eff_cr0 & ~cr0_f1) != 0u || (eff_cr4 & ~cr4_f1) != 0u)
                    return false;
                return vmcs_codec::write_seg(ops, kVmcsGuestCsSel, kVmcsGuestCsBase, kVmcsGuestCsLimit, kVmcsGuestCsAr,
                                             s.cs) &&
                       vmcs_codec::write_seg(ops, kVmcsGuestDsSel, kVmcsGuestDsBase, kVmcsGuestDsLimit, kVmcsGuestDsAr,
                                             s.ds) &&
                       vmcs_codec::write_seg(ops, kVmcsGuestEsSel, kVmcsGuestEsBase, kVmcsGuestEsLimit, kVmcsGuestEsAr,
                                             s.es) &&
                       vmcs_codec::write_seg(ops, kVmcsGuestFsSel, kVmcsGuestFsBase, kVmcsGuestFsLimit, kVmcsGuestFsAr,
                                             s.fs) &&
                       vmcs_codec::write_seg(ops, kVmcsGuestGsSel, kVmcsGuestGsBase, kVmcsGuestGsLimit, kVmcsGuestGsAr,
                                             s.gs) &&
                       vmcs_codec::write_seg(ops, kVmcsGuestSsSel, kVmcsGuestSsBase, kVmcsGuestSsLimit, kVmcsGuestSsAr,
                                             s.ss) &&
                       vmcs_codec::write_seg(ops, kVmcsGuestTrSel, kVmcsGuestTrBase, kVmcsGuestTrLimit, kVmcsGuestTrAr,
                                             s.tr) &&
                       vmcs_codec::write_seg(ops, kVmcsGuestLdtrSel, kVmcsGuestLdtrBase, kVmcsGuestLdtrLimit,
                                             kVmcsGuestLdtrAr, s.ldtr) &&
                       vmcs_codec::vmcs_write(ops, kVmcsGuestGdtrBase, s.gdt_base) &&
                       vmcs_codec::vmcs_write(ops, kVmcsGuestGdtrLimit, s.gdt_limit) &&
                       vmcs_codec::vmcs_write(ops, kVmcsGuestIdtrBase, s.idt_base) &&
                       vmcs_codec::vmcs_write(ops, kVmcsGuestIdtrLimit, s.idt_limit) &&
                       vmcs_codec::vmcs_write(ops, kVmcsGuestCr0, eff_cr0) &&
                       vmcs_codec::vmcs_write(ops, kVmcsGuestCr3, s.cr3) &&
                       vmcs_codec::vmcs_write(ops, kVmcsGuestCr4, eff_cr4) &&
                       vmcs_codec::vmcs_write(ops, kVmcsGuestEfer, s.efer) &&
                       vmcs_codec::vmcs_write(ops, kVmcsGuestDr7, s.dr7) &&
                       vmcs_codec::vmcs_write(ops, kVmcsGuestSysenterCs, s.sysenter_cs) &&
                       vmcs_codec::vmcs_write(ops, kVmcsGuestSysenterEsp, s.sysenter_esp) &&
                       vmcs_codec::vmcs_write(ops, kVmcsGuestSysenterEip, s.sysenter_eip);
            }

            void vcpu::compute_effective_controls(const hv_cpu_controls &ctrl, bool irq_win,
                                                  bool update_managed, uint32_t &primary,
                                                  uint32_t &secondary) const noexcept {
                const auto &cpu = *this;
                const bool irq_window = irq_win;
                if (cpu.has_raw_controls) {
                    primary = cpu.raw_primary_controls | (UINT32_C(1) << 31);
                    secondary = cpu.raw_secondary_controls | (UINT32_C(1) << 1);
                    if (update_managed)
                        apply_managed_controls(primary, secondary, ctrl, irq_window);
                    return;
                }
                primary = 0u;
                secondary = 0u;
                apply_managed_controls(primary, secondary, ctrl, irq_window);
            }

            uint32_t vmcs_codec::adjust_vmx_control(const lvh_ops &ops, uint32_t msr, uint32_t true_msr,
                                        uint32_t desired) noexcept {
                if (!ops.read_msr)
                    return desired;
                uint64_t basic = 0u;
                uint32_t ctl_msr = msr;
                if (true_msr != 0u && ops.read_msr(ops.context, kMsrVmxBasic, &basic) &&
                    (basic & (UINT64_C(1) << 55)) != 0u) {
                    ctl_msr = true_msr;
                }
                uint64_t raw = 0u;
                if (!ops.read_msr(ops.context, ctl_msr, &raw))
                    return desired;
                const uint32_t allowed0 = static_cast<uint32_t>(raw);
                const uint32_t allowed1 = static_cast<uint32_t>(raw >> 32);
                if (allowed1 == 0u)
                    return desired;
                return (desired | allowed0) & allowed1;
            }

            bool vcpu::write_controls_to_vmcs(const lvh_ops &ops, const hv_cpu_controls &ctrl,
                                              bool irq_win, bool update_managed) const noexcept {
                const auto &cpu = *this;
                const bool irq_window = irq_win;
                uint32_t primary = 0u;
                uint32_t secondary = 0u;
                (cpu).compute_effective_controls( ctrl, irq_window, update_managed, primary, secondary);
                if (!cpu.has_raw_controls) {
                    if ((cpu.sregs.cr0 & 1u) == 0u)
                        secondary |= UINT32_C(1) << 7;  // Unrestricted Guest for real-mode boot
                    const uint32_t with_tpr_shadow =
                        vmcs_codec::adjust_vmx_control(ops, kMsrVmxProcbasedCtls, kMsrVmxTrueProcbasedCtls,
                                                       primary | (UINT32_C(1) << 21));
                    if (cpu.vapic_page_pa != 0u && (with_tpr_shadow & (UINT32_C(1) << 21)) != 0u) {
                        if (!vmcs_codec::vmcs_write(ops, 0x2012u, cpu.vapic_page_pa) ||
                            !vmcs_codec::vmcs_write(ops, 0x401cu, 0u))
                            return false;
                        primary |= UINT32_C(1) << 21;  // Use TPR shadow (zero-exit MOV CR8)
                        primary &= ~((UINT32_C(1) << 19) | (UINT32_C(1) << 20));
                    } else {
                        primary |= (UINT32_C(1) << 19) | (UINT32_C(1) << 20);  // Fallback: CR8-load/store exiting
                    }
                    const uint32_t with_ple =
                        vmcs_codec::adjust_vmx_control(ops, kMsrVmxProcbasedCtls2, 0u,
                                                       secondary | (UINT32_C(1) << 10));
                    if (cpu.vapic_page_pa != 0u && (with_ple & (UINT32_C(1) << 10)) != 0u) {
                        if (!vmcs_codec::vmcs_write(ops, 0x4020u, UINT32_C(128)) ||
                            !vmcs_codec::vmcs_write(ops, 0x4022u, UINT32_C(4096)))
                            return false;
                        secondary |= UINT32_C(1) << 10;  // PAUSE-loop exiting (PLE)
                    }
                }
                if (ctrl.intercept_msr && cpu.msr_bitmap_pa != 0u) {
                    if (!vmcs_codec::vmcs_write(ops, kVmcsMsrBitmapAddr, cpu.msr_bitmap_pa))
                        return false;
                    primary |= UINT32_C(1) << 28;
                } else {
                    primary &= ~(UINT32_C(1) << 28);
                }
                const uint32_t eff_primary =
                    vmcs_codec::adjust_vmx_control(ops, kMsrVmxProcbasedCtls, kMsrVmxTrueProcbasedCtls, primary);
                const uint32_t eff_secondary =
                    vmcs_codec::adjust_vmx_control(ops, kMsrVmxProcbasedCtls2, 0u, secondary);
                return vmcs_codec::vmcs_write(ops, kVmcsPrimaryControls, eff_primary) &&
                       vmcs_codec::vmcs_write(ops, kVmcsSecondaryControls, eff_secondary);
            }

            bool vcpu::write_msr_swap_to_vmcs(const lvh_ops &ops) const noexcept {
                const auto &cpu = *this;
                cpu.hw_msr_list_active = false;
                const uint64_t entry_addr = cpu.msr_entry_count ? cpu.msr_swap_pa : 0u;
                const uint64_t exit_addr = cpu.msr_exit_count ? (cpu.msr_swap_pa + 2048u) : 0u;
                return vmcs_codec::vmcs_write(ops, kVmcsEntryMsrLoadAddr, entry_addr) &&
                       vmcs_codec::vmcs_write(ops, kVmcsEntryMsrLoadCount, cpu.msr_entry_count) &&
                       vmcs_codec::vmcs_write(ops, kVmcsExitMsrStoreAddr, exit_addr) &&
                       vmcs_codec::vmcs_write(ops, kVmcsExitMsrStoreCount, cpu.msr_exit_count) &&
                       vmcs_codec::vmcs_write(ops, 0x2008u, 0u) &&
                       vmcs_codec::vmcs_write(ops, 0x4010u, 0u);
            }

            bool vmcs_codec::write_host_state_to_vmcs(const lvh_ops &ops, const lvh_host &h) noexcept {
                if (h.cs == 0u)
                    return true;
                return vmcs_codec::vmcs_write(ops, 0x0c00u, h.es) &&
                       vmcs_codec::vmcs_write(ops, 0x0c02u, h.cs) &&
                       vmcs_codec::vmcs_write(ops, 0x0c04u, h.ss) &&
                       vmcs_codec::vmcs_write(ops, 0x0c06u, h.ds) &&
                       vmcs_codec::vmcs_write(ops, 0x0c08u, h.fs) &&
                       vmcs_codec::vmcs_write(ops, 0x0c0au, h.gs) &&
                       vmcs_codec::vmcs_write(ops, 0x0c0cu, h.tr) &&
                       vmcs_codec::vmcs_write(ops, 0x4c00u, h.sysenter_cs) &&
                       vmcs_codec::vmcs_write(ops, 0x2c00u, h.pat) &&
                       vmcs_codec::vmcs_write(ops, 0x2c02u, h.efer) &&
                       vmcs_codec::vmcs_write(ops, 0x6c00u, h.cr0) &&
                       vmcs_codec::vmcs_write(ops, 0x6c02u, h.cr3) &&
                       vmcs_codec::vmcs_write(ops, 0x6c04u, h.cr4) &&
                       vmcs_codec::vmcs_write(ops, 0x6c06u, h.fs_base) &&
                       vmcs_codec::vmcs_write(ops, 0x6c08u, h.gs_base) &&
                       vmcs_codec::vmcs_write(ops, 0x6c0au, h.tr_base) &&
                       vmcs_codec::vmcs_write(ops, 0x6c0cu, h.gdt_base) &&
                       vmcs_codec::vmcs_write(ops, 0x6c0eu, h.idt_base) &&
                       vmcs_codec::vmcs_write(ops, 0x6c10u, h.sysenter_esp) &&
                       vmcs_codec::vmcs_write(ops, 0x6c12u, h.sysenter_eip);
            }

            bool vmcs_codec::read_seg_from_vmcs(const pcpu &slot, uint32_t sel_f, uint32_t base_f, uint32_t lim_f,
                                    uint32_t ar_f, hv_seg &s, bool strict) noexcept {
                uint64_t v = 0;
                if (slot.read_vmcs(sel_f, v))
                    s.selector = static_cast<uint16_t>(v);
                else if (strict)
                    return false;
                if (slot.read_vmcs(base_f, v))
                    s.base = v;
                else if (strict)
                    return false;
                if (slot.read_vmcs(lim_f, v))
                    s.limit = static_cast<uint32_t>(v);
                else if (strict)
                    return false;
                if (slot.read_vmcs(ar_f, v))
                    s.attr = static_cast<uint32_t>(v);
                else if (strict)
                    return false;
                return true;
            }

            bool vcpu::snapshot_live_vmcs(const pcpu &slot, bool strict, bool *fresh_progress) noexcept {
                auto &cpu = *this;
                if (fresh_progress)
                    *fresh_progress = false;
                if (!slot.has_vmcs_reader())
                    return !strict;
                hv_gprs gprs = cpu.gprs;
                hv_sregs sregs = cpu.sregs;
                hv_cpu_controls controls = cpu.controls;
                uint64_t msr_pat = cpu.msr_pat;
                uint32_t raw_pri = cpu.raw_primary_controls;
                uint32_t raw_sec = cpu.raw_secondary_controls;
                bool has_raw = cpu.has_raw_controls;
                bool irq_win = cpu.irq_window;
                bool got_pri = false;
                bool got_sec = false;

                auto rd = [&](uint32_t field, uint64_t &out) noexcept -> bool {
                    return slot.read_vmcs(field, out);
                };
                uint64_t v = 0;
                const bool got_rip = rd(kVmcsGuestRip, v);
                if (got_rip) gprs.rip = v; else if (strict) return false;
                const bool got_rsp = rd(kVmcsGuestRsp, v);
                if (got_rsp) gprs.rsp = v; else if (strict) return false;
                const bool got_rflags = rd(kVmcsGuestRflags, v);
                if (got_rflags) gprs.rflags = v; else if (strict) return false;
                if (rd(kVmcsGuestPat, v)) msr_pat = v; else if (strict) return false;
                if (!vmcs_codec::read_seg_from_vmcs(slot, kVmcsGuestCsSel, kVmcsGuestCsBase, kVmcsGuestCsLimit, kVmcsGuestCsAr,
                                        sregs.cs, strict))
                    return false;
                if (!vmcs_codec::read_seg_from_vmcs(slot, kVmcsGuestDsSel, kVmcsGuestDsBase, kVmcsGuestDsLimit, kVmcsGuestDsAr,
                                        sregs.ds, strict))
                    return false;
                if (!vmcs_codec::read_seg_from_vmcs(slot, kVmcsGuestEsSel, kVmcsGuestEsBase, kVmcsGuestEsLimit, kVmcsGuestEsAr,
                                        sregs.es, strict))
                    return false;
                if (!vmcs_codec::read_seg_from_vmcs(slot, kVmcsGuestFsSel, kVmcsGuestFsBase, kVmcsGuestFsLimit, kVmcsGuestFsAr,
                                        sregs.fs, strict))
                    return false;
                if (!vmcs_codec::read_seg_from_vmcs(slot, kVmcsGuestGsSel, kVmcsGuestGsBase, kVmcsGuestGsLimit, kVmcsGuestGsAr,
                                        sregs.gs, strict))
                    return false;
                if (!vmcs_codec::read_seg_from_vmcs(slot, kVmcsGuestSsSel, kVmcsGuestSsBase, kVmcsGuestSsLimit, kVmcsGuestSsAr,
                                        sregs.ss, strict))
                    return false;
                if (!vmcs_codec::read_seg_from_vmcs(slot, kVmcsGuestTrSel, kVmcsGuestTrBase, kVmcsGuestTrLimit, kVmcsGuestTrAr,
                                        sregs.tr, strict))
                    return false;
                if (!vmcs_codec::read_seg_from_vmcs(slot, kVmcsGuestLdtrSel, kVmcsGuestLdtrBase, kVmcsGuestLdtrLimit,
                                        kVmcsGuestLdtrAr, sregs.ldtr, strict))
                    return false;
                if (rd(kVmcsGuestGdtrBase, v)) sregs.gdt_base = v; else if (strict) return false;
                if (rd(kVmcsGuestGdtrLimit, v)) sregs.gdt_limit = static_cast<uint32_t>(v); else if (strict) return false;
                if (rd(kVmcsGuestIdtrBase, v)) sregs.idt_base = v; else if (strict) return false;
                if (rd(kVmcsGuestIdtrLimit, v)) sregs.idt_limit = static_cast<uint32_t>(v); else if (strict) return false;
                if (rd(kVmcsGuestCr0, v)) sregs.cr0 = v; else if (strict) return false;
                if (rd(kVmcsGuestCr3, v)) sregs.cr3 = v; else if (strict) return false;
                if (rd(kVmcsGuestCr4, v)) sregs.cr4 = v; else if (strict) return false;
                if (rd(kVmcsGuestEfer, v)) sregs.efer = v; else if (strict) return false;
                if (rd(kVmcsGuestDr7, v)) sregs.dr7 = v; else if (strict) return false;
                if (rd(kVmcsGuestSysenterCs, v)) sregs.sysenter_cs = static_cast<uint32_t>(v); else if (strict) return false;
                if (rd(kVmcsGuestSysenterEsp, v)) sregs.sysenter_esp = v; else if (strict) return false;
                if (rd(kVmcsGuestSysenterEip, v)) sregs.sysenter_eip = v; else if (strict) return false;
                if (rd(kVmcsPrimaryControls, v)) {
                    raw_pri = static_cast<uint32_t>(v);
                    got_pri = true;
                    irq_win = (v & (UINT64_C(1) << 2)) != 0u;
                    controls.intercept_hlt = (v & (UINT64_C(1) << 7)) != 0u;
                    controls.intercept_cr3 = (v & ((UINT64_C(1) << 15) | (UINT64_C(1) << 16))) != 0u;
                    controls.intercept_io = (v & (UINT64_C(1) << 24)) != 0u;
                    controls.intercept_msr = (v & (UINT64_C(1) << 28)) != 0u;
                } else if (strict) {
                    return false;
                }
                if (rd(kVmcsSecondaryControls, v)) {
                    raw_sec = static_cast<uint32_t>(v);
                    got_sec = true;
                    controls.enable_apicv = (v & (UINT64_C(1) << 0)) != 0u;
                } else if (strict) {
                    return false;
                }
                if (got_pri && got_sec)
                    has_raw = true;

                cpu.gprs = gprs;
                cpu.sregs = sregs;
                cpu.controls = controls;
                cpu.msr_pat = msr_pat;
                cpu.raw_primary_controls = raw_pri;
                cpu.raw_secondary_controls = raw_sec;
                cpu.has_raw_controls = has_raw;
                cpu.irq_window = irq_win;
                if (fresh_progress)
                    *fresh_progress = got_rip && got_rsp && got_rflags;
                return true;
            }

            bool vcpu::sync_full_vmcs(const lvh_ops &ops, const lvh_host &host) const noexcept {
                const auto &cpu = *this;
                if (!vmcs_codec::write_host_state_to_vmcs(ops, host))
                    return false;
                if (!vmcs_codec::vmcs_write(ops, kVmcsLinkPtr, UINT64_MAX))
                    return false;
                const uint32_t pin_ctls =
                    vmcs_codec::adjust_vmx_control(ops, kMsrVmxPinbasedCtls, kMsrVmxTruePinbasedCtls,
                                                   UINT32_C(1) << 6);
                cpu.has_preempt_timer = (pin_ctls & (UINT32_C(1) << 6)) != 0u;
                const uint32_t exit_desired =
                    (UINT32_C(1) << 9) | (UINT32_C(1) << 15) | (UINT32_C(1) << 18) | (UINT32_C(1) << 19) |
                    (UINT32_C(1) << 20) | (UINT32_C(1) << 21);
                const uint32_t exit_ctls =
                    vmcs_codec::adjust_vmx_control(ops, kMsrVmxExitCtls, kMsrVmxTrueExitCtls, exit_desired);
                uint32_t entry_desired = (UINT32_C(1) << 14) | (UINT32_C(1) << 15);
                if ((cpu.sregs.efer & (UINT64_C(1) << 10)) != 0u)
                    entry_desired |= (UINT32_C(1) << 9);  // IA-32e mode guest
                const uint32_t entry_ctls =
                    vmcs_codec::adjust_vmx_control(ops, kMsrVmxEntryCtls, kMsrVmxTrueEntryCtls, entry_desired);
                if (!vmcs_codec::vmcs_write(ops, kVmcsPinControls, pin_ctls) ||
                    !vmcs_codec::vmcs_write(ops, kVmcsExceptionBitmap, 0u) ||
                    !vmcs_codec::vmcs_write(ops, kVmcsExitControls, exit_ctls) ||
                    !vmcs_codec::vmcs_write(ops, kVmcsEntryControls, entry_ctls) ||
                    !vmcs_codec::vmcs_write(ops, kVmcsGuestActivityState, 0u) ||
                    !vmcs_codec::vmcs_write(ops, kVmcsGuestInterruptibility, 0u) ||
                    !vmcs_codec::vmcs_write(ops, kVmcsCr0Mask, 0u) ||
                    /* Mask CR4.VMXE (bit 13, 0x2000) only; CR4.PGE (bit 7, 0x80) remains unmasked. */
                    !vmcs_codec::vmcs_write(ops, kVmcsCr4Mask, UINT64_C(1) << 13) ||
                    !vmcs_codec::vmcs_write(ops, kVmcsCr0ReadShadow, cpu.sregs.cr0) ||
                    !vmcs_codec::vmcs_write(ops, kVmcsCr4ReadShadow, cpu.sregs.cr4 & ~(UINT64_C(1) << 13)))
                    return false;
                if (!vmcs_codec::vmcs_write(ops, kVmcsEptp, cpu.eptp))
                    return false;
                if (!vmcs_codec::vmcs_write(ops, kVmcsGuestPat, cpu.msr_pat))
                    return false;
                if (!vmcs_codec::write_regs_to_vmcs(ops, cpu.gprs))
                    return false;
                if (!vmcs_codec::write_sregs_to_vmcs(ops, cpu.sregs))
                    return false;
                if (!(cpu).write_controls_to_vmcs(ops, cpu.controls, cpu.irq_window, false))
                    return false;
                if (!(cpu).write_msr_swap_to_vmcs(ops))
                    return false;
                if (cpu.has_pending_event && !pcpu::put_event(ops, cpu.pending_event))
                    return false;
                return true;
            }


        namespace {
            void init_default_xstate(hv_xstate &xs) noexcept {
                xs = {};
                xs.layout_version = kHvXstateLayoutV1;
                xs.supported_mask = kHvXstateCapXcr0 | kHvXstateCapFxsave;
                xs.xcr0 = 1u;
                xs.xss = 0u;
                xs.fxsave[0] = 0x7fu;
                xs.fxsave[1] = 0x03u;
                xs.fxsave[24] = 0x80u;
                xs.fxsave[25] = 0x1fu;
            }
        }  // namespace


            hv_status vcpu::run_on_pcpu(uint32_t target_pcpu, bool (*fn)(void *) noexcept, void *fn_ctx) noexcept {
                auto &cpu = *this;
                if (cpu.smp.current_pcpu && cpu.smp.current_pcpu(cpu.smp.ctx) == target_pcpu)
                    return fn(fn_ctx) ? hv_status::ok : hv_status::hw_fault;
                if (cpu.smp.call_on_pcpu) {
                    const uint64_t token = cpu.next_call_token ? cpu.next_call_token++ : 1u;
                    if (cpu.next_call_token == 0)
                        cpu.next_call_token = 1u;
                    const auto cst = cpu.smp.call_on_pcpu(cpu.smp.ctx, target_pcpu, fn, fn_ctx, token);
                    switch (cst) {
                        case smp_call_status::ok:
                            return hv_status::ok;
                        case smp_call_status::unsupported:
                            return hv_status::unsupported;
                        case smp_call_status::offline:
                            return hv_status::invalid_state;
                        case smp_call_status::busy:
                            return hv_status::busy;
                        case smp_call_status::timed_out_unconfirmed:
                            cpu.unconfirmed_call_token = token;
                            cpu.unconfirmed_pcpu = static_cast<int32_t>(target_pcpu);
                            return hv_status::hw_fault;
                        case smp_call_status::failed:
                        default:
                            return hv_status::hw_fault;
                    }
                }
                if (!cpu.smp.current_pcpu)
                    return fn(fn_ctx) ? hv_status::ok : hv_status::hw_fault;
                return hv_status::unsupported;
            }

            bool vcpu::check_unconfirmed_retired() noexcept {
                auto &cpu = *this;
                if (cpu.unconfirmed_call_token == 0)
                    return true;
                if (!cpu.smp.is_call_retired || cpu.unconfirmed_pcpu < 0)
                    return false;
                if (!cpu.smp.is_call_retired(cpu.smp.ctx, static_cast<uint32_t>(cpu.unconfirmed_pcpu),
                                             cpu.unconfirmed_call_token))
                    return false;
                cpu.unconfirmed_call_token = 0;
                cpu.unconfirmed_pcpu = -1;
                return true;
            }


            bool vcpu::release_vmcs_page(lvh_context *owner_sess) noexcept {
                auto &cpu = *this;
                if (cpu.vmcs_pa == 0)
                    return true;
                if (cpu.vmcs_allocated_via_host_pages) {
                    if (cpu.pages.try_free_page)
                        return cpu.pages.try_free_page(cpu.pages.ctx, cpu.vmcs_pa, cpu.vmcs_va);
                    if (!cpu.pages.free_page)
                        return false;
                    cpu.pages.free_page(cpu.pages.ctx, cpu.vmcs_pa, cpu.vmcs_va);
                    return true;
                }
                if (!owner_sess || !owner_sess->owner.memory.release)
                    return false;
                return owner_sess->owner.memory.release(owner_sess->owner.memory.context, cpu.vmcs_pa);
            }

            bool vcpu::release_msr_swap_page(lvh_context *owner_sess) noexcept {
                auto &cpu = *this;
                if (cpu.msr_swap_pa == 0)
                    return true;
                if (cpu.msr_swap_allocated_via_host_pages) {
                    if (cpu.pages.try_free_page)
                        return cpu.pages.try_free_page(cpu.pages.ctx, cpu.msr_swap_pa, cpu.msr_swap_va);
                    if (!cpu.pages.free_page)
                        return false;
                    cpu.pages.free_page(cpu.pages.ctx, cpu.msr_swap_pa, cpu.msr_swap_va);
                    return true;
                }
                if (!owner_sess || !owner_sess->owner.memory.release)
                    return false;
                return owner_sess->owner.memory.release(owner_sess->owner.memory.context, cpu.msr_swap_pa);
            }

            void vcpu::populate_msr_swap_page() const noexcept {
                const auto &cpu = *this;
                if (!cpu.msr_swap_va)
                    return;
                auto *bytes = static_cast<unsigned char *>(cpu.msr_swap_va);
                for (unsigned i = 0; i < 4096u; ++i)
                    bytes[i] = 0u;
                auto *entry_hw = reinterpret_cast<hv_msr_swap_entry *>(bytes);
                for (uint32_t i = 0; i < cpu.msr_entry_count; ++i)
                    entry_hw[i] = cpu.msr_entry_load[i];
                auto *exit_hw = reinterpret_cast<hv_msr_swap_entry *>(bytes + 2048u);
                for (uint32_t i = 0; i < cpu.msr_exit_count; ++i)
                    exit_hw[i] = cpu.msr_exit_store[i];
            }

            hv_status vcpu::ensure_msr_swap_page(lvh_context &sess, uint32_t target_pcpu) noexcept {
                auto &cpu = *this;
                const uint32_t pcpu_id = target_pcpu;
                if (cpu.msr_entry_count == 0 && cpu.msr_exit_count == 0)
                    return hv_status::ok;
                if (cpu.msr_swap_pa == 0) {
                    uint64_t pa = 0;
                    void *va = nullptr;
                    bool via_host_pages = false;
                    if (cpu.pages.alloc_page && cpu.pages.try_free_page) {
                        if (!cpu.pages.alloc_page(cpu.pages.ctx, pa, va))
                            return hv_status::no_memory;
                        via_host_pages = true;
                    } else if (sess.owner.memory.allocate && sess.owner.memory.release) {
                        pa = sess.owner.memory.allocate(sess.owner.memory.context);
                        if (pa != 0 && sess.owner.memory.map)
                            va = sess.owner.memory.map(sess.owner.memory.context, pa);
                    } else if (cpu.pages.alloc_page && cpu.pages.free_page) {
                        if (!cpu.pages.alloc_page(cpu.pages.ctx, pa, va))
                            return hv_status::no_memory;
                        via_host_pages = true;
                    } else {
                        return hv_status::invalid_state;
                    }
                    if (pa == 0)
                        return hv_status::no_memory;
                    if ((pa & 4095u) != 0 || va == nullptr) {
                        cpu.msr_swap_pa = pa;
                        cpu.msr_swap_va = va;
                        cpu.msr_swap_allocated_via_host_pages = via_host_pages;
                        if (!(cpu).release_msr_swap_page( &sess)) {
                            cpu.msr_swap_owner_pcpu = static_cast<int32_t>(pcpu_id);
                            sess.quarantined = true;
                        } else {
                            cpu.msr_swap_pa = 0;
                            cpu.msr_swap_va = nullptr;
                            cpu.msr_swap_allocated_via_host_pages = false;
                        }
                        return hv_status::hw_fault;
                    }
                    cpu.msr_swap_pa = pa;
                    cpu.msr_swap_va = va;
                    cpu.msr_swap_allocated_via_host_pages = via_host_pages;
                    cpu.msr_swap_owner_pcpu = static_cast<int32_t>(pcpu_id);
                }
                (cpu).populate_msr_swap_page();
                return hv_status::ok;
            }

            bool vcpu::release_msr_bitmap_page(lvh_context *owner_sess) noexcept {
                auto &cpu = *this;
                if (cpu.msr_bitmap_pa == 0)
                    return true;
                if (cpu.msr_bitmap_allocated_via_host_pages) {
                    if (cpu.pages.try_free_page)
                        return cpu.pages.try_free_page(cpu.pages.ctx, cpu.msr_bitmap_pa, cpu.msr_bitmap_va);
                    if (!cpu.pages.free_page)
                        return false;
                    cpu.pages.free_page(cpu.pages.ctx, cpu.msr_bitmap_pa, cpu.msr_bitmap_va);
                    return true;
                }
                if (!owner_sess || !owner_sess->owner.memory.release)
                    return false;
                return owner_sess->owner.memory.release(owner_sess->owner.memory.context, cpu.msr_bitmap_pa);
            }

            hv_status vcpu::ensure_msr_bitmap_page(lvh_context &sess, uint32_t target_pcpu) noexcept {
                auto &cpu = *this;
                const uint32_t pcpu_id = target_pcpu;
                if (!cpu.controls.intercept_msr || cpu.msr_bitmap_pa != 0u)
                    return hv_status::ok;
                uint64_t pa = 0;
                void *va = nullptr;
                bool via_host_pages = false;
                if (cpu.pages.alloc_page && cpu.pages.try_free_page) {
                    if (!cpu.pages.alloc_page(cpu.pages.ctx, pa, va))
                        return hv_status::no_memory;
                    via_host_pages = true;
                } else if (sess.owner.memory.allocate && sess.owner.memory.release) {
                    pa = sess.owner.memory.allocate(sess.owner.memory.context);
                    if (pa != 0 && sess.owner.memory.map)
                        va = sess.owner.memory.map(sess.owner.memory.context, pa);
                } else if (cpu.pages.alloc_page && cpu.pages.free_page) {
                    if (!cpu.pages.alloc_page(cpu.pages.ctx, pa, va))
                        return hv_status::no_memory;
                    via_host_pages = true;
                } else {
                    return hv_status::ok;  // Fallback: leave bit 28 clear (unconditional MSR trap)
                }
                if (pa == 0)
                    return hv_status::no_memory;
                if ((pa & 4095u) != 0 || va == nullptr) {
                    cpu.msr_bitmap_pa = pa;
                    cpu.msr_bitmap_va = va;
                    cpu.msr_bitmap_allocated_via_host_pages = via_host_pages;
                    if (!(cpu).release_msr_bitmap_page( &sess)) {
                        cpu.msr_bitmap_owner_pcpu = static_cast<int32_t>(pcpu_id);
                        sess.quarantined = true;
                    } else {
                        cpu.msr_bitmap_pa = 0;
                        cpu.msr_bitmap_va = nullptr;
                        cpu.msr_bitmap_allocated_via_host_pages = false;
                    }
                    return hv_status::hw_fault;
                }
                auto *bytes = static_cast<unsigned char *>(va);
                for (unsigned i = 0; i < 4096u; ++i)
                    bytes[i] = 0xffu;
                /* Hardware-switched MSRs (VMCS guest-state + VM-entry/exit MSR lists)
                 * can execute natively without trapping on every user/kernel switch. */
                auto allow_low_msr = [bytes](uint32_t msr) noexcept {
                    bytes[msr / 8u] &= static_cast<unsigned char>(~(1u << (msr % 8u)));
                    bytes[2048u + msr / 8u] &= static_cast<unsigned char>(~(1u << (msr % 8u)));
                };
                auto allow_high_msr = [bytes](uint32_t off) noexcept {
                    bytes[1024u + off / 8u] &= static_cast<unsigned char>(~(1u << (off % 8u)));
                    bytes[3072u + off / 8u] &= static_cast<unsigned char>(~(1u << (off % 8u)));
                };
                for (uint32_t msr = 0x174u; msr <= 0x176u; ++msr)
                    allow_low_msr(msr);
                for (uint32_t off = 0x81u; off <= 0x84u; ++off)
                    allow_high_msr(off);
                for (uint32_t off = 0x100u; off <= 0x103u; ++off)
                    allow_high_msr(off);
                cpu.msr_bitmap_pa = pa;
                cpu.msr_bitmap_va = va;
                cpu.msr_bitmap_allocated_via_host_pages = via_host_pages;
                cpu.msr_bitmap_owner_pcpu = static_cast<int32_t>(pcpu_id);
                return hv_status::ok;
            }

            bool vcpu::release_vapic_page(lvh_context *owner_sess) noexcept {
                auto &cpu = *this;
                if (cpu.vapic_page_pa == 0u)
                    return true;
                if (cpu.vapic_allocated_via_host_pages) {
                    if (cpu.pages.try_free_page)
                        return cpu.pages.try_free_page(cpu.pages.ctx, cpu.vapic_page_pa, cpu.vapic_page_va);
                    if (!cpu.pages.free_page)
                        return false;
                    cpu.pages.free_page(cpu.pages.ctx, cpu.vapic_page_pa, cpu.vapic_page_va);
                    return true;
                }
                if (!owner_sess || !owner_sess->owner.memory.release)
                    return false;
                return owner_sess->owner.memory.release(owner_sess->owner.memory.context, cpu.vapic_page_pa);
            }

            hv_status vcpu::ensure_vapic_page(lvh_context &sess, uint32_t target_pcpu) noexcept {
                auto &cpu = *this;
                if (cpu.vapic_page_pa != 0u)
                    return hv_status::ok;
                uint64_t pa = 0u;
                void *va = nullptr;
                bool via_host_pages = false;
                if (cpu.pages.alloc_page && cpu.pages.try_free_page) {
                    if (!cpu.pages.alloc_page(cpu.pages.ctx, pa, va))
                        return hv_status::no_memory;
                    via_host_pages = true;
                } else if (sess.owner.memory.allocate && sess.owner.memory.release) {
                    pa = sess.owner.memory.allocate(sess.owner.memory.context);
                    if (pa != 0u && sess.owner.memory.map)
                        va = sess.owner.memory.map(sess.owner.memory.context, pa);
                } else if (cpu.pages.alloc_page && cpu.pages.free_page) {
                    if (!cpu.pages.alloc_page(cpu.pages.ctx, pa, va))
                        return hv_status::no_memory;
                    via_host_pages = true;
                } else {
                    return hv_status::ok;
                }
                if (pa == 0u)
                    return hv_status::no_memory;
                if ((pa & 4095u) != 0u || va == nullptr) {
                    cpu.vapic_page_pa = pa;
                    cpu.vapic_page_va = va;
                    cpu.vapic_allocated_via_host_pages = via_host_pages;
                    if (!cpu.release_vapic_page(&sess)) {
                        cpu.vapic_owner_pcpu = static_cast<int32_t>(target_pcpu);
                        sess.quarantined = true;
                    } else {
                        cpu.vapic_page_pa = 0u;
                        cpu.vapic_page_va = nullptr;
                        cpu.vapic_allocated_via_host_pages = false;
                    }
                    return hv_status::hw_fault;
                }
                auto *bytes = static_cast<unsigned char *>(va);
                for (unsigned i = 0u; i < 4096u; ++i)
                    bytes[i] = 0u;
                cpu.vapic_page_pa = pa;
                cpu.vapic_page_va = va;
                cpu.vapic_allocated_via_host_pages = via_host_pages;
                cpu.vapic_owner_pcpu = static_cast<int32_t>(target_pcpu);
                return hv_status::ok;
            }


            void vmcs_codec::sync_gprs_to_native(const hv_gprs &in, uint64_t *native_gpr) noexcept {
                if (!native_gpr)
                    return;
                native_gpr[0] = in.rax;
                native_gpr[1] = in.rbx;
                native_gpr[2] = in.rcx;
                native_gpr[3] = in.rdx;
                native_gpr[4] = in.rsi;
                native_gpr[5] = in.rdi;
                native_gpr[6] = in.rbp;
                native_gpr[7] = in.r8;
                native_gpr[8] = in.r9;
                native_gpr[9] = in.r10;
                native_gpr[10] = in.r11;
                native_gpr[11] = in.r12;
                native_gpr[12] = in.r13;
                native_gpr[13] = in.r14;
                native_gpr[14] = in.r15;
            }

            void vmcs_codec::sync_gprs_from_native(hv_gprs &out, const uint64_t *native_gpr) noexcept {
                if (!native_gpr)
                    return;
                out.rax = native_gpr[0];
                out.rbx = native_gpr[1];
                out.rcx = native_gpr[2];
                out.rdx = native_gpr[3];
                out.rsi = native_gpr[4];
                out.rdi = native_gpr[5];
                out.rbp = native_gpr[6];
                out.r8 = native_gpr[7];
                out.r9 = native_gpr[8];
                out.r10 = native_gpr[9];
                out.r11 = native_gpr[10];
                out.r12 = native_gpr[11];
                out.r13 = native_gpr[12];
                out.r14 = native_gpr[13];
                out.r15 = native_gpr[14];
            }






        bool vcpu::msr_swap_call_fn(void *raw) noexcept {
            auto *cpu = static_cast<vcpu *>(raw);
            if (!cpu || !cpu->remote_call.sess)
                return false;
            if (auto *slot = pcpu::registered(cpu->pcpu_id)) {
                if (cpu->ensure_current_vmcs(*slot) != hv_status::ok)
                    return false;
            }
            const auto &ops = cpu->remote_call.sess->owner;
            if (!ops.vmwrite)
                return false;
            const uint64_t entry_pa = cpu->remote_call.msr_entry_count ? cpu->remote_call.msr_swap_pa : 0u;
            const uint64_t exit_pa =
                cpu->remote_call.msr_exit_count ? (cpu->remote_call.msr_swap_pa + 2048u) : 0u;
            const uint64_t prev_entry_pa =
                cpu->remote_call.prev_msr_entry_count ? cpu->remote_call.msr_swap_pa : 0u;
            const uint64_t prev_exit_pa =
                cpu->remote_call.prev_msr_exit_count ? (cpu->remote_call.msr_swap_pa + 2048u) : 0u;
            const uint32_t fields[4] = {
                kVmcsEntryMsrLoadAddr,
                kVmcsEntryMsrLoadCount,
                kVmcsExitMsrStoreAddr,
                kVmcsExitMsrStoreCount,
            };
            const uint64_t next_vals[4] = {
                entry_pa,
                cpu->remote_call.msr_entry_count,
                exit_pa,
                cpu->remote_call.msr_exit_count,
            };
            const uint64_t prev_vals[4] = {
                prev_entry_pa,
                cpu->remote_call.prev_msr_entry_count,
                prev_exit_pa,
                cpu->remote_call.prev_msr_exit_count,
            };
            unsigned written = 0u;
            for (; written < 4u; ++written) {
                if (!ops.vmwrite(ops.context, fields[written], next_vals[written]))
                    break;
            }
            if (written == 4u)
                return true;
            bool rollback_ok = true;
            for (unsigned i = written; i > 0u; --i) {
                if (!ops.vmwrite(ops.context, fields[i - 1u], prev_vals[i - 1u]))
                    rollback_ok = false;
            }
            if (!rollback_ok)
                cpu->remote_call.vmcs_active_on_fail = true;
            return false;
        }

        bool vcpu::vmclear_call_fn(void *raw) noexcept {
            auto *cpu = static_cast<vcpu *>(raw);
            if (!cpu || !cpu->remote_call.sess || !pcpu::can_clear_vmcs(*cpu->remote_call.sess))
                return false;
            if (!cpu->remote_call.skip_snapshot &&
                cpu->remote_call.vmcs_pa == cpu->vmcs_pa && !cpu->nested_l2_active()) {
                auto *slot = pcpu::registered(cpu->pcpu_id);
                if (!slot || !slot->has_vmcs_reader() ||
                    cpu->ensure_current_vmcs(*slot) != hv_status::ok ||
                    !(*cpu).snapshot_live_vmcs(*slot, true)) {
                    cpu->remote_call.snapshot_failed = true;
                    return false;
                }
                vmcs_codec::sync_gprs_from_native(cpu->gprs, cpu->native_gpr);
            }
            const auto *core = pcpu::registered(static_cast<int32_t>(cpu->remote_call.pcpu_id));
            return pcpu::clear_vmcs(core, *cpu->remote_call.sess, cpu->remote_call.vmcs_pa);
        }

        bool vcpu::bind_call_fn(void *raw) noexcept {
            auto *cpu = static_cast<vcpu *>(raw);
            if (!cpu || !cpu->remote_call.sess)
                return false;
            auto *sess = cpu->remote_call.sess;
            if (!sess->cpu.active || !cpu->vmcs_pa || !sess->owner.vmclear || !sess->owner.vmptrld)
                return false;
            if (!sess->owner.vmclear(sess->owner.context, cpu->vmcs_pa))
                return false;
            if (cpu->native_resume)
                *cpu->native_resume = 0u;
            auto *slot = pcpu::registered(static_cast<int32_t>(cpu->remote_call.pcpu_id));
            const uint64_t prev_pa = (slot && slot->transport.current_vmcs && slot->transport.run_ctx)
                                         ? slot->transport.current_vmcs(slot->transport.run_ctx)
                                         : 0u;
            if (prev_pa != 0u && prev_pa != cpu->vmcs_pa) {
                if (!slot->transport.switch_vmcs ||
                    !slot->transport.switch_vmcs(slot->transport.run_ctx, prev_pa, cpu->vmcs_pa))
                    return false;
            } else {
                if (!sess->owner.vmptrld(sess->owner.context, cpu->vmcs_pa))
                    return false;
            }
            const bool fault_rebind_ok =
                !(cpu->native_ctx && slot && slot->transport.rebind_native_fault) ||
                slot->transport.rebind_native_fault(cpu->native_ctx, cpu->remote_call.pcpu_id);
            if (!fault_rebind_ok || !(*cpu).sync_full_vmcs(sess->owner, sess->host)) {
                if (!sess->owner.vmclear(sess->owner.context, cpu->vmcs_pa)) {
                    cpu->remote_call.vmcs_active_on_fail = true;
                } else if (prev_pa != 0u && prev_pa != cpu->vmcs_pa) {
                    if (!sess->owner.vmptrld(sess->owner.context, prev_pa))
                        cpu->remote_call.vmcs_active_on_fail = true;
                }
                return false;
            }
            return true;
        }

        hv_status vcpu::ensure_current_vmcs(pcpu &slot, bool allow_l2, pcpu::vmcs_ref *ref) noexcept {
            auto &cpu = *this;
            if (!allow_l2 && cpu._nested._active)
                return hv_status::busy;
            const uint64_t target_pa =
                (allow_l2 && cpu._nested._active) ? cpu._nested._exec_pa : cpu.vmcs_pa;
            if (target_pa == 0u || (!cpu._nested._active && cpu.vmcs_cleared))
                return hv_status::invalid_state;
            if (cpu.smp.current_pcpu &&
                cpu.smp.current_pcpu(cpu.smp.ctx) != static_cast<uint32_t>(cpu.pcpu_id))
                return hv_status::invalid_state;
            auto &sess = *slot.transport.session;
            if (!sess.cpu.active || sess.quarantined)
                return hv_status::invalid_state;
            bool changed = false;
            const auto result = slot.load_vmcs(target_pa, changed, ref);
            if (changed && allow_l2 && cpu._nested._active)
                cpu._nested._hardware_pa = target_pa;
            return result;
        }


        void vcpu::set_host(const host_ops &host) noexcept {
            auto &cpu = *this;
            cpu.smp = host.smp;
            cpu.pages = host.pages;
        }

        hv_status vcpu::init(uint32_t vcpu_id, uint64_t root_token) noexcept {
            auto &cpu = *this;
            if (root_token == 0)
                return hv_status::invalid_arg;
            if (_nested.logical())
                return hv_status::busy;
            cpu = {};
            cpu.vcpu_id = vcpu_id;
            cpu.pcpu_id = -1;
            cpu.vmcs_owner_pcpu = -1;
            cpu.vmcs_active_pcpu = -1;
            cpu.unconfirmed_pcpu = -1;
            cpu.msr_swap_owner_pcpu = -1;
            cpu.msr_bitmap_owner_pcpu = -1;
            cpu.vapic_owner_pcpu = -1;
            cpu.next_call_token = 1u;
            cpu.xstate_required_mask = kHvXstateCapXcr0;
            init_default_xstate(cpu.xstate);
            cpu.eptp = root_token;
            cpu.msr_pat = 0x0007040600070406ull;
            return _ept_link.attach(root_token);
        }

        hv_status vcpu::destroy() noexcept {
            auto &cpu = *this;
            const int32_t page_owner_pcpu =
                cpu.msr_swap_pa != 0u ? cpu.msr_swap_owner_pcpu
                                      : (cpu.msr_bitmap_pa != 0u ? cpu.msr_bitmap_owner_pcpu : cpu.vmcs_owner_pcpu);
            const bool page_quarantine_cleanup =
                (cpu.vmcs_pa != 0u && cpu.vmcs_owner_pcpu == page_owner_pcpu) ||
                (cpu.msr_swap_pa != 0u && cpu.msr_swap_owner_pcpu == page_owner_pcpu) ||
                (cpu.msr_bitmap_pa != 0u && cpu.msr_bitmap_owner_pcpu == page_owner_pcpu);
            if (cpu.running || cpu._nested._active)
                return hv_status::busy;
            if (!(cpu).check_unconfirmed_retired())
                return hv_status::hw_fault;
            if (cpu.pcpu_id >= 0)
                return hv_status::busy;
            if (!destroy_ept02())
                return hv_status::hw_fault;
            if (cpu.vmcs_active_pcpu >= 0) {
                auto *active_slot = pcpu::registered(cpu.vmcs_active_pcpu);
                if (!active_slot || !active_slot->transport.session ||
                    !active_slot->transport.session->owner.vmclear)
                    return hv_status::hw_fault;
                cpu.remote_call = {};
                cpu.remote_call.sess = active_slot->transport.session;
                cpu.remote_call.vmcs_pa = cpu.vmcs_pa;
                cpu.remote_call.skip_snapshot = true;
                const auto vst = (cpu).run_on_pcpu( static_cast<uint32_t>(cpu.vmcs_active_pcpu),
                                             &vmclear_call_fn, &cpu);
                if (vst != hv_status::ok)
                    return hv_status::hw_fault;
                cpu.vmcs_active_pcpu = -1;
                if (__atomic_load_n(&active_slot->uncleared_vmcs, __ATOMIC_ACQUIRE) > 0u)
                    __atomic_sub_fetch(&active_slot->uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
                if (__atomic_load_n(&active_slot->uncleared_vmcs, __ATOMIC_ACQUIRE) == 0u && !active_slot->permanent_quarantine)
                    active_slot->transport.session->quarantined = false;
            }
            if (cpu._nested._active_pcpu >= 0) {
                auto *l2_slot = pcpu::registered(cpu._nested._active_pcpu);
                if (!l2_slot || !l2_slot->transport.session ||
                    !l2_slot->transport.session->owner.vmclear || cpu._nested._hardware_pa == 0u)
                    return hv_status::hw_fault;
                cpu.remote_call = {};
                cpu.remote_call.sess = l2_slot->transport.session;
                cpu.remote_call.vmcs_pa = cpu._nested._hardware_pa;
                cpu.remote_call.skip_snapshot = true;
                const auto l2st = (cpu).run_on_pcpu( static_cast<uint32_t>(cpu._nested._active_pcpu),
                                              &vmclear_call_fn, &cpu);
                if (l2st != hv_status::ok)
                    return hv_status::hw_fault;
                cpu._nested._hardware_pa = 0u;
                cpu._nested._active_pcpu = -1;
                if (__atomic_load_n(&l2_slot->uncleared_vmcs, __ATOMIC_ACQUIRE) > 0u)
                    __atomic_sub_fetch(&l2_slot->uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
                if (__atomic_load_n(&l2_slot->uncleared_vmcs, __ATOMIC_ACQUIRE) == 0u && !l2_slot->permanent_quarantine)
                    l2_slot->transport.session->quarantined = false;
            }
            if (cpu.vapic_page_pa != 0u) {
                auto *vslot = pcpu::registered(cpu.vapic_owner_pcpu);
                lvh_context *vowner_sess = vslot ? vslot->transport.session : nullptr;
                if (!cpu.release_vapic_page(vowner_sess))
                    return hv_status::hw_fault;
                cpu.vapic_page_pa = 0u;
                cpu.vapic_page_va = nullptr;
                cpu.vapic_allocated_via_host_pages = false;
                cpu.vapic_owner_pcpu = -1;
            }
            if (cpu.msr_bitmap_pa != 0) {
                auto *bslot = pcpu::registered(cpu.msr_bitmap_owner_pcpu);
                lvh_context *bowner_sess = bslot ? bslot->transport.session : nullptr;
                if (!(cpu).release_msr_bitmap_page( bowner_sess))
                    return hv_status::hw_fault;
                cpu.msr_bitmap_pa = 0;
                cpu.msr_bitmap_va = nullptr;
                cpu.msr_bitmap_allocated_via_host_pages = false;
                cpu.msr_bitmap_owner_pcpu = -1;
            }
            if (cpu.msr_swap_pa != 0) {
                auto *mslot = pcpu::registered(cpu.msr_swap_owner_pcpu);
                lvh_context *mowner_sess = mslot ? mslot->transport.session : nullptr;
                if (!(cpu).release_msr_swap_page( mowner_sess))
                    return hv_status::hw_fault;
                cpu.msr_swap_pa = 0;
                cpu.msr_swap_va = nullptr;
                cpu.msr_swap_allocated_via_host_pages = false;
                cpu.msr_swap_owner_pcpu = -1;
            }
            if (cpu.vmcs_pa != 0) {
                auto *slot = pcpu::registered(cpu.vmcs_owner_pcpu);
                lvh_context *owner_sess = slot ? slot->transport.session : nullptr;
                if (!(cpu).release_vmcs_page( owner_sess))
                    return hv_status::hw_fault;
                untrack_owned_vmcs_page(cpu.vmcs_pa);
                if (slot && __atomic_load_n(&slot->owned_vmcs, __ATOMIC_ACQUIRE) > 0u)
                    __atomic_sub_fetch(&slot->owned_vmcs, 1u, __ATOMIC_ACQ_REL);
                cpu.vmcs_pa = 0;
                cpu.vmcs_va = nullptr;
                cpu.vmcs_allocated_via_host_pages = false;
                cpu.vmcs_owner_pcpu = -1;
            }
            if (page_quarantine_cleanup && page_owner_pcpu >= 0) {
                auto *owner_slot = pcpu::registered(static_cast<uint32_t>(page_owner_pcpu));
                if (owner_slot && !owner_slot->permanent_quarantine &&
                    __atomic_load_n(&owner_slot->uncleared_vmcs, __ATOMIC_ACQUIRE) == 0u)
                    owner_slot->transport.session->quarantined = false;
            }
            _ept_link.detach(cpu.eptp);
            _nested.release_vmcs12();
            cpu = {};
            cpu.pcpu_id = -1;
            cpu.vmcs_owner_pcpu = -1;
            cpu.vmcs_active_pcpu = -1;
            cpu.unconfirmed_pcpu = -1;
            cpu.msr_swap_owner_pcpu = -1;
            cpu.msr_bitmap_owner_pcpu = -1;
            cpu.vapic_owner_pcpu = -1;
            cpu.next_call_token = 1u;
            return hv_status::ok;
        }

        hv_status vcpu::can_bind(uint32_t pcpu_id) const noexcept {
            const auto &cpu = *this;
            if (cpu.running || cpu._nested._active)
                return hv_status::busy;
            if (cpu.eptp == 0 || cpu.vmcs_active_pcpu >= 0 || cpu._nested._active_pcpu >= 0 ||
                cpu.unconfirmed_call_token != 0)
                return hv_status::invalid_state;
            if (cpu.pcpu_id >= 0 && static_cast<uint32_t>(cpu.pcpu_id) != pcpu_id && cpu.vmcs_pa != 0) {
                if (const auto *src_slot = pcpu::registered(cpu.pcpu_id);
                    src_slot && src_slot->transport.session &&
                    src_slot->transport.session->vmcs.page == cpu.vmcs_pa &&
                    src_slot->transport.session->vmcs.borrowed)
                    return hv_status::busy;
            }
            if (auto *slot = pcpu::at(pcpu_id))
                return slot->admit_binding(cpu.xstate_required_mask, nullptr);
            return hv_status::invalid_arg;
        }

        hv_status vcpu::bind(uint32_t pcpu_id) noexcept {
            auto &cpu = *this;
            if (cpu.running || cpu._nested._active)
                return hv_status::busy;
            if (cpu.eptp == 0 || cpu.vmcs_active_pcpu >= 0 || cpu.unconfirmed_call_token != 0)
                return hv_status::invalid_state;
            if (cpu.pcpu_id >= 0 && static_cast<uint32_t>(cpu.pcpu_id) != pcpu_id && cpu.vmcs_pa != 0) {
                if (const auto *src_slot = pcpu::registered(cpu.pcpu_id);
                    src_slot && src_slot->transport.session &&
                    src_slot->transport.session->vmcs.page == cpu.vmcs_pa &&
                    src_slot->transport.session->vmcs.borrowed)
                    return hv_status::busy;
            }
            auto *slot_ptr = pcpu::at(pcpu_id);
            if (!slot_ptr)
                return hv_status::invalid_arg;
            pcpu::bound pin_guard{};
            const auto admit = slot_ptr->bind(cpu.xstate_required_mask, pin_guard);
            if (admit != hv_status::ok)
                return admit;
            auto &slot = *slot_ptr;
            auto &sess = *pin_guard.session;

            bool allocated_here = false;
            if (cpu.vmcs_pa == 0) {
                uint64_t pa = 0;
                void *va = nullptr;
                bool via_host_pages = false;
                if (cpu.pages.alloc_page && cpu.pages.try_free_page) {
                    if (!cpu.pages.alloc_page(cpu.pages.ctx, pa, va))
                        return hv_status::no_memory;
                    via_host_pages = true;
                } else if (sess.owner.memory.allocate && sess.owner.memory.release) {
                    pa = sess.owner.memory.allocate(sess.owner.memory.context);
                } else if (cpu.pages.alloc_page && cpu.pages.free_page) {
                    if (!cpu.pages.alloc_page(cpu.pages.ctx, pa, va))
                        return hv_status::no_memory;
                    via_host_pages = true;
                } else {
                    return hv_status::invalid_state;
                }
                if (pa == 0)
                    return hv_status::no_memory;
                if ((pa & ~UINT64_C(4095)) == (sess.cpu.page & ~UINT64_C(4095))) {
                    slot.permanent_quarantine = true;
                    sess.quarantined = true;
                    return hv_status::hw_fault;
                }
                auto init_vmcs_region = [&]() noexcept -> bool {
                    if (via_host_pages && va != nullptr) {
                        const unsigned bits =
                            (sess.basic & (UINT64_C(1) << 48)) ? 32u : sess.caps.physical_bits;
                        if (bits < 32u || bits > 52u || !pa || (pa & 4095u) ||
                            pa > ((UINT64_C(1) << bits) - 4096u) || (reinterpret_cast<uintptr_t>(va) & 7u))
                            return false;
                        auto *bytes = static_cast<unsigned char *>(va);
                        for (unsigned i = 0; i < 4096u; ++i)
                            bytes[i] = 0u;
                        const uint32_t rev = static_cast<uint32_t>(sess.basic & 0x7fffffffu);
                        for (unsigned i = 0; i < 4u; ++i)
                            bytes[i] = static_cast<unsigned char>(rev >> (8u * i));
                        return true;
                    }
                    return vmx_region_initialize(pa, sess.basic, sess.caps.physical_bits, &sess.owner.memory);
                };
                if (!init_vmcs_region()) {
                    cpu.vmcs_pa = pa;
                    cpu.vmcs_va = va;
                    cpu.vmcs_allocated_via_host_pages = via_host_pages;
                    if (!(cpu).release_vmcs_page( &sess)) {
                        cpu.vmcs_owner_pcpu = static_cast<int32_t>(pcpu_id);
                        __atomic_add_fetch(&slot.owned_vmcs, 1u, __ATOMIC_ACQ_REL);
                        slot.permanent_quarantine = true;
                        sess.quarantined = true;
                    } else {
                        cpu.vmcs_pa = 0;
                        cpu.vmcs_va = nullptr;
                        cpu.vmcs_allocated_via_host_pages = false;
                    }
                    return hv_status::hw_fault;
                }
                cpu.vmcs_pa = pa;
                cpu.vmcs_va = va;
                cpu.vmcs_allocated_via_host_pages = via_host_pages;
                cpu.vmcs_owner_pcpu = static_cast<int32_t>(pcpu_id);
                __atomic_add_fetch(&slot.owned_vmcs, 1u, __ATOMIC_ACQ_REL);
                track_owned_vmcs_page(pa);
                allocated_here = true;
            }

            const auto mst = (cpu).ensure_msr_swap_page( sess, pcpu_id);
            if (mst != hv_status::ok)
                return mst;
            if (slot.transport.enter_native != nullptr) {
                const auto vst = cpu.ensure_vapic_page(sess, pcpu_id);
                if (vst != hv_status::ok)
                    return vst;
            }
            const bool msr_bitmap_allocated_here = (cpu.msr_bitmap_pa == 0u);
            const auto bmst = (cpu).ensure_msr_bitmap_page( sess, pcpu_id);
            if (bmst != hv_status::ok) {
                if (allocated_here && (cpu).release_vmcs_page( &sess)) {
                    untrack_owned_vmcs_page(cpu.vmcs_pa);
                    if (__atomic_load_n(&slot.owned_vmcs, __ATOMIC_ACQUIRE) > 0u)
                        __atomic_sub_fetch(&slot.owned_vmcs, 1u, __ATOMIC_ACQ_REL);
                    cpu.vmcs_pa = 0;
                    cpu.vmcs_va = nullptr;
                    cpu.vmcs_allocated_via_host_pages = false;
                    cpu.vmcs_owner_pcpu = -1;
                }
                return bmst;
            }

            cpu.remote_call = {};
            cpu.remote_call.sess = &sess;
            cpu.remote_call.vmcs_pa = cpu.vmcs_pa;
            cpu.remote_call.pcpu_id = pcpu_id;
            const auto bst = (cpu).run_on_pcpu( pcpu_id, &bind_call_fn, &cpu);
            if (bst != hv_status::ok) {
                if (cpu.unconfirmed_call_token != 0 || cpu.remote_call.vmcs_active_on_fail) {
                    cpu.vmcs_active_pcpu = static_cast<int32_t>(pcpu_id);
                    __atomic_add_fetch(&slot.uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
                    sess.quarantined = true;
                } else if (bst == hv_status::unsupported || bst == hv_status::invalid_state ||
                           bst == hv_status::busy) {
                    if (msr_bitmap_allocated_here && cpu.msr_bitmap_pa != 0u &&
                        (cpu).release_msr_bitmap_page( &sess)) {
                        cpu.msr_bitmap_pa = 0;
                        cpu.msr_bitmap_va = nullptr;
                        cpu.msr_bitmap_allocated_via_host_pages = false;
                        cpu.msr_bitmap_owner_pcpu = -1;
                    }
                    if (allocated_here && (cpu).release_vmcs_page( &sess)) {
                        untrack_owned_vmcs_page(cpu.vmcs_pa);
                        if (__atomic_load_n(&slot.owned_vmcs, __ATOMIC_ACQUIRE) > 0u)
                            __atomic_sub_fetch(&slot.owned_vmcs, 1u, __ATOMIC_ACQ_REL);
                        cpu.vmcs_pa = 0;
                        cpu.vmcs_va = nullptr;
                        cpu.vmcs_allocated_via_host_pages = false;
                        cpu.vmcs_owner_pcpu = -1;
                    }
                }
                return bst;
            }
            cpu.pcpu_id = static_cast<int32_t>(pcpu_id);
            cpu.vmcs_cleared = false;
            pin_guard.commit();
            _ept_link.bind(cpu.eptp);
            return hv_status::ok;
        }

        hv_status vcpu::unbind_impl(bool skip_snapshot) noexcept {
            auto &cpu = *this;
            if (cpu.running || cpu._nested._active)
                return hv_status::busy;
            if (!(cpu).check_unconfirmed_retired())
                return hv_status::hw_fault;
            if (cpu.pcpu_id < 0)
                return hv_status::invalid_state;
            auto *slot = pcpu::registered(cpu.pcpu_id);
            if (!slot)
                return hv_status::unsupported;
            auto &sess = *slot->transport.session;
            const bool page_cleanup_quarantine =
                skip_snapshot &&
                ((cpu.vmcs_pa != 0u && cpu.vmcs_owner_pcpu == cpu.pcpu_id) ||
                 (cpu.msr_swap_pa != 0u && cpu.msr_swap_owner_pcpu == cpu.pcpu_id) ||
                 (cpu.msr_bitmap_pa != 0u && cpu.msr_bitmap_owner_pcpu == cpu.pcpu_id));
            if (!sess.cpu.active ||
                (sess.quarantined && cpu.vmcs_active_pcpu != cpu.pcpu_id && !page_cleanup_quarantine))
                return hv_status::invalid_state;

            if (cpu._nested._hardware_pa != 0u) {
                cpu.remote_call = {};
                cpu.remote_call.sess = &sess;
                cpu.remote_call.vmcs_pa = cpu._nested._hardware_pa;
                cpu.remote_call.skip_snapshot = true;
                const auto l2st = (cpu).run_on_pcpu( static_cast<uint32_t>(cpu.pcpu_id), &vmclear_call_fn, &cpu);
                if (l2st != hv_status::ok) {
                    if (cpu.unconfirmed_call_token != 0) {
                        if (cpu._nested._active_pcpu < 0) {
                            cpu._nested._active_pcpu = cpu.pcpu_id;
                            __atomic_add_fetch(&slot->uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
                            sess.quarantined = true;
                        }
                    }
                    return hv_status::hw_fault;
                }
                cpu._nested._hardware_pa = 0u;
                if (cpu._nested._active_pcpu == cpu.pcpu_id) {
                    cpu._nested._active_pcpu = -1;
                    if (__atomic_load_n(&slot->uncleared_vmcs, __ATOMIC_ACQUIRE) > 0u)
                        __atomic_sub_fetch(&slot->uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
                    if (__atomic_load_n(&slot->uncleared_vmcs, __ATOMIC_ACQUIRE) == 0u && !slot->permanent_quarantine)
                        sess.quarantined = false;
                }
            }
            cpu._nested._cleared_pa = 0u;
            cpu._nested._launched = false;

            if (cpu.vmcs_pa != 0 && !cpu.vmcs_cleared) {
                cpu.remote_call = {};
                cpu.remote_call.sess = &sess;
                cpu.remote_call.vmcs_pa = cpu.vmcs_pa;
                cpu.remote_call.skip_snapshot = skip_snapshot;
                const auto vst = (cpu).run_on_pcpu( static_cast<uint32_t>(cpu.pcpu_id), &vmclear_call_fn, &cpu);
                if (vst != hv_status::ok) {
                    if (cpu.unconfirmed_call_token != 0) {
                        if (cpu.vmcs_active_pcpu < 0) {
                            cpu.vmcs_active_pcpu = cpu.pcpu_id;
                            __atomic_add_fetch(&slot->uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
                            sess.quarantined = true;
                        }
                        return hv_status::hw_fault;
                    }
                    if (vst == hv_status::busy || cpu.remote_call.snapshot_failed)
                        return hv_status::busy;
                    return hv_status::hw_fault;
                }
                cpu.vmcs_cleared = true;
                if (cpu.native_resume)
                    *cpu.native_resume = 0u;
                if (sess.vmcs.page == cpu.vmcs_pa && sess.vmcs.borrowed) {
                    sess.ready = false;
                    sess.vmcs.detached = true;
                    sess.vmcs.page = 0;
                    sess.vmcs.borrowed = false;
                }
            }

            if (cpu.vmcs_active_pcpu == cpu.pcpu_id) {
                cpu.vmcs_active_pcpu = -1;
                if (__atomic_load_n(&slot->uncleared_vmcs, __ATOMIC_ACQUIRE) > 0u)
                    __atomic_sub_fetch(&slot->uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
                if (__atomic_load_n(&slot->uncleared_vmcs, __ATOMIC_ACQUIRE) == 0u && !slot->permanent_quarantine)
                    sess.quarantined = false;
            }
            if (__atomic_load_n(&slot->active_vcpus, __ATOMIC_ACQUIRE) > 0u)
                __atomic_sub_fetch(&slot->active_vcpus, 1u, __ATOMIC_ACQ_REL);
            _ept_link.unbind(cpu.eptp);
            cpu.pcpu_id = -1;
            cpu.vmcs_cleared = false;
            return hv_status::ok;
        }

        hv_status vcpu::unbind() noexcept {
            return unbind_impl(false);
        }

        hv_status vcpu::unbind_for_destroy() noexcept {
            return unbind_impl(true);
        }

        hv_status vcpu::get_regs(hv_gprs &out) noexcept {
            auto &cpu = *this;
            vmcs_codec::sync_gprs_from_native(cpu.gprs, cpu.native_gpr);
            out = cpu.gprs;
            return hv_status::ok;
        }

        hv_status vcpu::set_regs(const hv_gprs &in) noexcept {
            auto &cpu = *this;
            if (auto *slot = pcpu::registered(cpu.pcpu_id)) {
                const auto sw = cpu.ensure_current_vmcs(*slot);
                if (sw != hv_status::ok)
                    return sw;
                if (!vmcs_codec::write_regs_to_vmcs(slot->transport.session->owner, in))
                    return hv_status::hw_fault;
            }
            cpu.gprs = in;
            vmcs_codec::sync_gprs_to_native(in, cpu.native_gpr);
            return hv_status::ok;
        }

        hv_status vcpu::commit_scalar_pio(uint64_t next_rip, uint64_t rax) noexcept {
            auto &cpu = *this;
            auto *slot = pcpu::registered(cpu.pcpu_id);
            if (!slot || !cpu.native_gpr || !cpu.native_ctx || cpu.running)
                return hv_status::invalid_state;
            const auto sw = cpu.ensure_current_vmcs(*slot);
            if (sw != hv_status::ok)
                return sw;
            // The only fallible write in this receipt. Do not replay the
            // cached RSP/RFLAGS; the native accumulator needs no VMCS write.
            if (!vmcs_codec::vmcs_write(slot->transport.session->owner, kVmcsGuestRip, next_rip))
                return hv_status::hw_fault;
            cpu.gprs.rip = next_rip;
            cpu.gprs.rax = rax;
            cpu.native_gpr[0] = rax;
            return hv_status::ok;
        }

        hv_status vcpu::get_sregs(hv_sregs &out) noexcept {
            auto &cpu = *this;
            out = cpu.sregs;
            return hv_status::ok;
        }

        hv_status vcpu::set_sregs(const hv_sregs &in) noexcept {
            auto &cpu = *this;
            if (auto *slot = pcpu::registered(cpu.pcpu_id)) {
                const auto sw = cpu.ensure_current_vmcs(*slot);
                if (sw != hv_status::ok)
                    return sw;
                const auto &ops = slot->transport.session->owner;
                if (!vmcs_codec::write_sregs_to_vmcs(ops, in))
                    return hv_status::hw_fault;
                if (((in.efer ^ cpu.sregs.efer) & (UINT64_C(1) << 10)) != 0u) {
                    uint32_t entry_desired = (UINT32_C(1) << 14) | (UINT32_C(1) << 15);
                    if ((in.efer & (UINT64_C(1) << 10)) != 0u)
                        entry_desired |= (UINT32_C(1) << 9);
                    const uint32_t entry_ctls =
                        vmcs_codec::adjust_vmx_control(ops, kMsrVmxEntryCtls, kMsrVmxTrueEntryCtls, entry_desired);
                    if (!vmcs_codec::vmcs_write(ops, kVmcsEntryControls, entry_ctls))
                        return hv_status::hw_fault;
                }
            }
            cpu.sregs = in;
            return hv_status::ok;
        }

        hv_status vcpu::get_msr(uint32_t msr, uint64_t &val) noexcept {
            auto &cpu = *this;
            switch (msr) {
                case kMsrEfer: val = cpu.sregs.efer; return hv_status::ok;
                case kMsrStar: val = cpu.msr_star; return hv_status::ok;
                case kMsrLstar: val = cpu.msr_lstar; return hv_status::ok;
                case kMsrCstar: val = cpu.msr_cstar; return hv_status::ok;
                case kMsrSfmask: val = cpu.msr_sfmask; return hv_status::ok;
                case kMsrFsBase: val = cpu.sregs.fs.base; return hv_status::ok;
                case kMsrGsBase: val = cpu.sregs.gs.base; return hv_status::ok;
                case kMsrKernelGsBase: val = cpu.msr_kernel_gs_base; return hv_status::ok;
                case kMsrTscAux: val = cpu.msr_tsc_aux; return hv_status::ok;
                case kMsrPat: val = cpu.msr_pat; return hv_status::ok;
                case kMsrApicBase: val = cpu.msr_apic_base; return hv_status::ok;
                case 0x808u:
                    if (!cpu.vapic_page_va)
                        return hv_status::unsupported;
                    val = static_cast<const volatile uint8_t *>(cpu.vapic_page_va)[0x80u];
                    return hv_status::ok;
                case kMsrSysenterCs: val = cpu.sregs.sysenter_cs; return hv_status::ok;
                case kMsrSysenterEsp: val = cpu.sregs.sysenter_esp; return hv_status::ok;
                case kMsrSysenterEip: val = cpu.sregs.sysenter_eip; return hv_status::ok;
                default: return hv_status::unsupported;
            }
        }

        hv_status vcpu::set_msr(uint32_t msr, uint64_t val) noexcept {
            auto &cpu = *this;
            if (auto *slot = pcpu::registered(cpu.pcpu_id)) {
                if (!slot->transport.session->cpu.active || slot->transport.session->quarantined)
                    return hv_status::invalid_state;
            }
            if (msr == kMsrPat || msr == kMsrEfer || msr == kMsrFsBase || msr == kMsrGsBase ||
                msr == kMsrSysenterCs || msr == kMsrSysenterEsp || msr == kMsrSysenterEip) {
                const uint32_t vmcs_field =
                    (msr == kMsrPat) ? kVmcsGuestPat :
                    (msr == kMsrEfer) ? kVmcsGuestEfer :
                    (msr == kMsrFsBase) ? kVmcsGuestFsBase :
                    (msr == kMsrGsBase) ? kVmcsGuestGsBase :
                    (msr == kMsrSysenterCs) ? kVmcsGuestSysenterCs :
                    (msr == kMsrSysenterEsp) ? kVmcsGuestSysenterEsp : kVmcsGuestSysenterEip;
                uint64_t stored_val = (msr == kMsrSysenterCs) ? (val & UINT64_C(0xffffffff)) : val;
                if (msr == kMsrEfer) {
                    /* Architectural IA32_EFER: only SCE(0), LME(8), LMA(10), NXE(11) are supported;
                     * toggling LME while CR0.PG=1 is illegal, and LMA is hardware-maintained. */
                    constexpr uint64_t kEferAllowed = UINT64_C(0xd01);
                    if ((stored_val & ~kEferAllowed) != 0u)
                        return hv_status::invalid_arg;
                    const bool pg = (cpu.sregs.cr0 & (UINT64_C(1) << 31)) != 0u;
                    const bool old_lme = (cpu.sregs.efer & (UINT64_C(1) << 8)) != 0u;
                    const bool new_lme = (stored_val & (UINT64_C(1) << 8)) != 0u;
                    if (pg && old_lme != new_lme)
                        return hv_status::invalid_arg;
                    const uint64_t lma_bit = cpu.sregs.efer & (UINT64_C(1) << 10);
                    stored_val = (stored_val & ~(UINT64_C(1) << 10)) | lma_bit;
                }
                if (auto *slot = pcpu::registered(cpu.pcpu_id)) {
                    const auto sw = cpu.ensure_current_vmcs(*slot);
                    if (sw != hv_status::ok)
                        return sw;
                    const auto &ops = slot->transport.session->owner;
                    if (msr == kMsrEfer) {
                        uint64_t old_guest_efer = 0u;
                        if (!slot->read_vmcs(kVmcsGuestEfer, old_guest_efer))
                            return hv_status::hw_fault;
                        uint32_t entry_desired = (UINT32_C(1) << 14) | (UINT32_C(1) << 15);
                        if ((stored_val & (UINT64_C(1) << 10)) != 0u)
                            entry_desired |= (UINT32_C(1) << 9);
                        const uint32_t entry_ctls =
                            vmcs_codec::adjust_vmx_control(ops, kMsrVmxEntryCtls, kMsrVmxTrueEntryCtls, entry_desired);
                        if (!vmcs_codec::vmcs_write(ops, vmcs_field, stored_val))
                            return hv_status::hw_fault;
                        if (!vmcs_codec::vmcs_write(ops, kVmcsEntryControls, entry_ctls)) {
                            if (!vmcs_codec::vmcs_write(ops, kVmcsGuestEfer, old_guest_efer))
                                slot->transport.session->quarantined = true;
                            return hv_status::hw_fault;
                        }
                    } else if (!vmcs_codec::vmcs_write(ops, vmcs_field, stored_val)) {
                        return hv_status::hw_fault;
                    }
                }
                if (msr == kMsrPat)
                    cpu.msr_pat = stored_val;
                else if (msr == kMsrEfer)
                    cpu.sregs.efer = stored_val;
                else if (msr == kMsrFsBase)
                    cpu.sregs.fs.base = stored_val;
                else if (msr == kMsrGsBase)
                    cpu.sregs.gs.base = stored_val;
                else if (msr == kMsrSysenterCs)
                    cpu.sregs.sysenter_cs = static_cast<uint32_t>(stored_val);
                else if (msr == kMsrSysenterEsp)
                    cpu.sregs.sysenter_esp = stored_val;
                else
                    cpu.sregs.sysenter_eip = stored_val;
                return hv_status::ok;
            }
            switch (msr) {
                case kMsrStar: cpu.msr_star = val; return hv_status::ok;
                case kMsrLstar: cpu.msr_lstar = val; return hv_status::ok;
                case kMsrCstar: cpu.msr_cstar = val; return hv_status::ok;
                case kMsrSfmask: cpu.msr_sfmask = val; return hv_status::ok;
                case kMsrKernelGsBase: cpu.msr_kernel_gs_base = val; return hv_status::ok;
                case kMsrTscAux: cpu.msr_tsc_aux = val; return hv_status::ok;
                case kMsrApicBase: cpu.msr_apic_base = val; return hv_status::ok;
                case 0x808u:
                    if (!cpu.vapic_page_va)
                        return hv_status::unsupported;
                    static_cast<volatile uint8_t *>(cpu.vapic_page_va)[0x80u] = static_cast<uint8_t>(val & 0xffu);
                    return hv_status::ok;
                default: return hv_status::unsupported;
            }
        }

        hv_status vcpu::get_xstate(hv_xstate &out) noexcept {
            auto &cpu = *this;
            if (cpu.running)
                return hv_status::busy;
            if (cpu.eptp == 0)
                return hv_status::invalid_state;
            out = cpu.xstate;
            out.layout_version = kHvXstateLayoutV1;
            out.reserved = 0u;
            if (auto *slot = pcpu::registered(cpu.pcpu_id)) {
                out.supported_mask = slot->xstate_cap();
            } else {
                out.supported_mask = kHvXstateCapXcr0 | kHvXstateCapFxsave | (cpu.xstate_required_mask & kHvXstateCapXss);
            }
            return hv_status::ok;
        }

        hv_status vcpu::set_xstate(const hv_xstate &in) noexcept {
            auto &cpu = *this;
            if (cpu.running)
                return hv_status::busy;
            if (cpu.eptp == 0)
                return hv_status::invalid_state;
            if (in.layout_version != kHvXstateLayoutV1 || in.reserved != 0u || in.supported_mask == 0u)
                return hv_status::invalid_arg;
            if ((in.supported_mask & ~kHvXstateCapAll) != 0u)
                return hv_status::unsupported;
            if ((in.supported_mask & kHvXstateCapXcr0) != 0u && (in.xcr0 & 1ull) == 0u)
                return hv_status::invalid_arg;
            if ((in.xstate_bv & ~kHvXstateLegacyBvMask) != 0u)
                return hv_status::invalid_arg;
            if (in.xss != 0u && (in.supported_mask & kHvXstateCapXss) == 0u)
                return hv_status::unsupported;
            const uint64_t req = in.supported_mask;
            if (auto *slot = pcpu::registered(cpu.pcpu_id)) {
                if (!slot->transport.session->cpu.active || slot->transport.session->quarantined)
                    return hv_status::invalid_state;
                const uint64_t cap = slot->xstate_cap();
                if ((req & ~cap) != 0u)
                    return hv_status::unsupported;
            }
            if ((req & kHvXstateCapXcr0) != 0u)
                cpu.xstate.xcr0 = in.xcr0;
            if ((req & kHvXstateCapXss) != 0u)
                cpu.xstate.xss = in.xss;
            else
                cpu.xstate.xss = 0u;
            if ((req & kHvXstateCapFxsave) != 0u) {
                for (size_t i = 0; i < kHvXstateFxsaveBytes; ++i)
                    cpu.xstate.fxsave[i] = in.fxsave[i];
            }
            cpu.xstate.xstate_bv = in.xstate_bv;
            cpu.xstate.layout_version = kHvXstateLayoutV1;
            cpu.xstate.reserved = 0u;
            cpu.xstate.supported_mask = req;
            cpu.xstate_required_mask = req;
            return hv_status::ok;
        }

        hv_status vcpu::set_msr_swap_list(const hv_msr_swap_entry *entry_load,
                                                 size_t entry_count, const hv_msr_swap_entry *exit_store,
                                                 size_t exit_count) noexcept {
            auto &cpu = *this;
            if (cpu.running || cpu._nested._active)
                return hv_status::busy;
            if (!(cpu).check_unconfirmed_retired())
                return hv_status::hw_fault;
            if (cpu.eptp == 0)
                return hv_status::invalid_state;
            if ((entry_count > 0 && !entry_load) || (exit_count > 0 && !exit_store))
                return hv_status::invalid_arg;
            if (entry_count > kHvMaxMsrSwapEntries || exit_count > kHvMaxMsrSwapEntries)
                return hv_status::invalid_arg;
            for (size_t i = 0; i < entry_count; ++i) {
                if (entry_load[i].reserved != 0u)
                    return hv_status::invalid_arg;
            }
            for (size_t i = 0; i < exit_count; ++i) {
                if (exit_store[i].reserved != 0u)
                    return hv_status::invalid_arg;
            }

            hv_msr_swap_entry prev_entry[kHvMaxMsrSwapEntries]{};
            hv_msr_swap_entry prev_exit[kHvMaxMsrSwapEntries]{};
            const uint32_t prev_entry_count = cpu.msr_entry_count;
            const uint32_t prev_exit_count = cpu.msr_exit_count;
            for (uint32_t i = 0; i < prev_entry_count; ++i)
                prev_entry[i] = cpu.msr_entry_load[i];
            for (uint32_t i = 0; i < prev_exit_count; ++i)
                prev_exit[i] = cpu.msr_exit_store[i];

            for (size_t i = 0; i < kHvMaxMsrSwapEntries; ++i) {
                cpu.msr_entry_load[i] = i < entry_count ? entry_load[i] : hv_msr_swap_entry{};
                cpu.msr_exit_store[i] = i < exit_count ? exit_store[i] : hv_msr_swap_entry{};
            }
            cpu.msr_entry_count = static_cast<uint32_t>(entry_count);
            cpu.msr_exit_count = static_cast<uint32_t>(exit_count);

            if (auto *slot = pcpu::registered(cpu.pcpu_id)) {
                auto &sess = *slot->transport.session;
                if (!sess.cpu.active || sess.quarantined) {
                    cpu.msr_entry_count = prev_entry_count;
                    cpu.msr_exit_count = prev_exit_count;
                    for (uint32_t i = 0; i < kHvMaxMsrSwapEntries; ++i) {
                        cpu.msr_entry_load[i] = i < prev_entry_count ? prev_entry[i] : hv_msr_swap_entry{};
                        cpu.msr_exit_store[i] = i < prev_exit_count ? prev_exit[i] : hv_msr_swap_entry{};
                    }
                    return hv_status::invalid_state;
                }
                const auto pst = (cpu).ensure_msr_swap_page( sess, static_cast<uint32_t>(cpu.pcpu_id));
                if (pst != hv_status::ok) {
                    cpu.msr_entry_count = prev_entry_count;
                    cpu.msr_exit_count = prev_exit_count;
                    for (uint32_t i = 0; i < kHvMaxMsrSwapEntries; ++i) {
                        cpu.msr_entry_load[i] = i < prev_entry_count ? prev_entry[i] : hv_msr_swap_entry{};
                        cpu.msr_exit_store[i] = i < prev_exit_count ? prev_exit[i] : hv_msr_swap_entry{};
                    }
                    return pst;
                }
                static_assert(kHvMaxMsrSwapEntries <= 255u, "MSR swap count must fit uint8_t");
                cpu.remote_call = {};
                cpu.remote_call.sess = &sess;
                cpu.remote_call.msr_swap_pa = cpu.msr_swap_pa;
                cpu.remote_call.msr_entry_count = cpu.msr_entry_count;
                cpu.remote_call.msr_exit_count = cpu.msr_exit_count;
                cpu.remote_call.prev_msr_entry_count = static_cast<uint8_t>(prev_entry_count);
                cpu.remote_call.prev_msr_exit_count = static_cast<uint8_t>(prev_exit_count);
                const auto wst = (cpu).run_on_pcpu( static_cast<uint32_t>(cpu.pcpu_id), &msr_swap_call_fn, &cpu);
                if (wst != hv_status::ok) {
                    if (cpu.unconfirmed_call_token != 0 || cpu.remote_call.vmcs_active_on_fail) {
                        if (cpu.vmcs_active_pcpu < 0) {
                            cpu.vmcs_active_pcpu = cpu.pcpu_id;
                            __atomic_add_fetch(&slot->uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
                            sess.quarantined = true;
                        } else {
                            sess.quarantined = true;
                        }
                        return hv_status::hw_fault;
                    }
                    cpu.msr_entry_count = prev_entry_count;
                    cpu.msr_exit_count = prev_exit_count;
                    for (uint32_t i = 0; i < kHvMaxMsrSwapEntries; ++i) {
                        cpu.msr_entry_load[i] = i < prev_entry_count ? prev_entry[i] : hv_msr_swap_entry{};
                        cpu.msr_exit_store[i] = i < prev_exit_count ? prev_exit[i] : hv_msr_swap_entry{};
                    }
                    (cpu).populate_msr_swap_page();
                    return wst;
                }
            }
            return hv_status::ok;
        }


        bool vcpu::quarantined() const noexcept {
            const auto &cpu = *this;
            if (cpu.unconfirmed_call_token != 0 || cpu.vmcs_active_pcpu >= 0)
                return true;
            if (auto *slot = pcpu::registered(cpu.pcpu_id)) {
                if (slot->transport.session && slot->transport.session->quarantined)
                    return true;
            }
            return false;
        }

        bool vcpu::on_bound_core() const noexcept {
            const auto &cpu = *this;
            if (cpu.pcpu_id < 0)
                return false;
            if (!cpu.smp.current_pcpu)
                return true;
            return cpu.smp.current_pcpu(cpu.smp.ctx) == static_cast<uint32_t>(cpu.pcpu_id);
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

        bool backend::owns_vmcs_page(uint64_t vmcs_pa) noexcept {
            if (vmcs_pa == 0)
                return false;
            for (size_t i = 0; i < kMaxTrackedVmcsPages; ++i) {
                if (__atomic_load_n(&g_owned_vmcs_pages[i], __ATOMIC_ACQUIRE) == vmcs_pa)
                    return true;
            }
            return false;
        }

        hv_status vcpu::set_controls(const hv_cpu_controls &ctrl) noexcept {
            auto &cpu = *this;
            if (ctrl.enable_apicv)
                return hv_status::unsupported;
            if (auto *slot = pcpu::registered(cpu.pcpu_id)) {
                const auto sw = cpu.ensure_current_vmcs(*slot);
                if (sw != hv_status::ok)
                    return sw;
                if (!slot->has_vmcs_reader())
                    return hv_status::unsupported;
                uint64_t live_pri = 0u;
                uint64_t live_sec = 0u;
                if (!slot->read_vmcs(kVmcsPrimaryControls, live_pri) ||
                    !slot->read_vmcs(kVmcsSecondaryControls, live_sec))
                    return hv_status::hw_fault;
                const uint32_t orig_pri = static_cast<uint32_t>(live_pri);
                const uint32_t orig_sec = static_cast<uint32_t>(live_sec);
                uint32_t primary = orig_pri;
                uint32_t secondary = orig_sec;
                apply_controls_only(primary, secondary, ctrl);
                if (ctrl.intercept_msr) {
                    const bool prev_intercept = cpu.controls.intercept_msr;
                    cpu.controls.intercept_msr = true;
                    const auto bmst = (cpu).ensure_msr_bitmap_page( *slot->transport.session,
                                                             static_cast<uint32_t>(cpu.pcpu_id));
                    cpu.controls.intercept_msr = prev_intercept;
                    if (bmst != hv_status::ok)
                        return bmst;
                }
                if (ctrl.intercept_msr && cpu.msr_bitmap_pa != 0u) {
                    if (!vmcs_codec::vmcs_write(slot->transport.session->owner, kVmcsMsrBitmapAddr, cpu.msr_bitmap_pa))
                        return hv_status::hw_fault;
                    primary |= UINT32_C(1) << 28;
                } else {
                    primary &= ~(UINT32_C(1) << 28);
                }
                if (!vmcs_codec::vmcs_write(slot->transport.session->owner, kVmcsPrimaryControls, primary))
                    return hv_status::hw_fault;
                if (!vmcs_codec::vmcs_write(slot->transport.session->owner, kVmcsSecondaryControls, secondary)) {
                    if (!vmcs_codec::vmcs_write(slot->transport.session->owner, kVmcsPrimaryControls, orig_pri)) {
                        if (cpu.vmcs_active_pcpu < 0) {
                            cpu.vmcs_active_pcpu = cpu.pcpu_id;
                            __atomic_add_fetch(&slot->uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
                        }
                        slot->transport.session->quarantined = true;
                    }
                    return hv_status::hw_fault;
                }
                cpu.raw_primary_controls = primary;
                cpu.raw_secondary_controls = secondary;
                cpu.has_raw_controls = true;
                cpu.irq_window = (primary & (UINT32_C(1) << 2)) != 0u;
                cpu.controls = ctrl;
                return hv_status::ok;
            }
            cpu.controls = ctrl;
            if (cpu.has_raw_controls)
                apply_controls_only(cpu.raw_primary_controls, cpu.raw_secondary_controls, cpu.controls);
            return hv_status::ok;
        }

        hv_status vcpu::inject_event(const hv_event &ev) noexcept {
            auto &cpu = *this;
            if (cpu.has_pending_event && ev.type == event_type::ext_irq && cpu.vapic_page_pa != 0u)
                return hv_status::busy;
            if (auto *slot = pcpu::registered(cpu.pcpu_id)) {
                const auto sw = cpu.ensure_current_vmcs(*slot);
                if (sw != hv_status::ok)
                    return sw;
                if (!cpu._nested._active && ev.type == event_type::ext_irq && slot->has_vmcs_reader() &&
                    cpu.vapic_page_pa != 0u) {
                    uint64_t g_intr = 0u;
                    const bool blocked_shadow =
                        slot->read_vmcs(kVmcsGuestInterruptibility, g_intr) && ((g_intr & 3u) != 0u);
                    const uint32_t vec_cls = static_cast<uint32_t>(ev.vector) >> 4;
                    const uint32_t tpr_cls =
                        cpu.vapic_page_va ? (static_cast<const volatile uint8_t *>(cpu.vapic_page_va)[0x80u] >> 4) : 0u;
                    if (blocked_shadow) {
                        (void)cpu.request_irq_window(true);
                        return hv_status::busy;
                    }
                    if (cpu.vapic_page_va != nullptr && vec_cls <= tpr_cls)
                        return hv_status::busy;
                }
                if (!pcpu::put_event(slot->transport.session->owner, ev))
                    return hv_status::hw_fault;
            }
            cpu.pending_event = ev;
            cpu.has_pending_event = true;
            return hv_status::ok;
        }

        hv_status vcpu::request_irq_window(bool enable) noexcept {
            auto &cpu = *this;
            if (auto *slot = pcpu::registered(cpu.pcpu_id)) {
                const auto sw = cpu.ensure_current_vmcs(*slot);
                if (sw != hv_status::ok)
                    return sw;
                if (!slot->has_vmcs_reader())
                    return hv_status::unsupported;
                uint64_t live_pri = 0u;
                if (!slot->read_vmcs(kVmcsPrimaryControls, live_pri))
                    return hv_status::hw_fault;
                uint32_t primary = static_cast<uint32_t>(live_pri) | (UINT32_C(1) << 31);
                if (enable)
                    primary |= UINT32_C(1) << 2;
                else
                    primary &= ~(UINT32_C(1) << 2);
                if (!vmcs_codec::vmcs_write(slot->transport.session->owner, kVmcsPrimaryControls, primary))
                    return hv_status::hw_fault;
                cpu.raw_primary_controls = primary;
                uint64_t live_sec = 0u;
                if (slot->read_vmcs(kVmcsSecondaryControls, live_sec)) {
                    cpu.raw_secondary_controls = static_cast<uint32_t>(live_sec);
                    cpu.has_raw_controls = true;
                }
                cpu.irq_window = enable;
                return hv_status::ok;
            } else if (cpu.has_raw_controls) {
                if (enable)
                    cpu.raw_primary_controls |= UINT32_C(1) << 2;
                else
                    cpu.raw_primary_controls &= ~(UINT32_C(1) << 2);
            }
            cpu.irq_window = enable;
            return hv_status::ok;
        }

        hv_status vcpu::set_tpr_threshold(uint8_t threshold) noexcept {
            auto &cpu = *this;
            if (cpu.running)
                return hv_status::busy;
            if (cpu.eptp == 0)
                return hv_status::invalid_state;
            if (!cpu.vapic_page_va)
                return hv_status::unsupported;
            cpu.tpr_threshold = static_cast<uint8_t>(threshold & 0xfu);
            return hv_status::ok;
        }

        hv_status vcpu::run(hv_exit &out_exit) noexcept {
            return run_with_enter(out_exit, nullptr);
        }

        hv_status vcpu::run_with_enter(hv_exit &out_exit, bool (*enter_override)(void *)) noexcept {
            const auto st = enter_once(out_exit, enter_override);
            // Keep the generic HVCPU transition held, but leave the hardware
            // run guard before programming L1/VMCS02. No second guest entry.
            return st == hv_status::ok ? consume_exit(out_exit) : st;
        }

        hv_status vcpu::enter_once(hv_exit &out_exit, bool (*enter_override)(void *)) noexcept {
            auto &cpu = *this;
            out_exit = {};
            if (cpu.running)
                return hv_status::busy;
            if (cpu.pcpu_id < 0 || cpu.eptp == 0)
                return hv_status::not_bound;
            auto *slot = pcpu::registered(cpu.pcpu_id);
            const bool use_override = enter_override != nullptr && cpu.native_ctx != nullptr;
            const bool has_direct_enter = slot && slot->transport.enter != nullptr && !use_override;
            const bool has_native_enter =
                slot && (use_override || slot->transport.enter_native != nullptr) && cpu.native_ctx != nullptr;
            if (!slot || !slot->has_vmcs_reader() || (!has_direct_enter && !has_native_enter))
                return hv_status::unsupported;
            const bool use_xstate = slot->transport.xstate_save != nullptr && slot->transport.xstate_load != nullptr;
            const bool use_msr = slot->transport.read_msr != nullptr && slot->transport.write_msr != nullptr;
            if (!has_direct_enter && has_native_enter && (!use_xstate || !use_msr))
                return hv_status::unsupported;
            if (cpu.smp.current_pcpu &&
                cpu.smp.current_pcpu(cpu.smp.ctx) != static_cast<uint32_t>(cpu.pcpu_id))
                return hv_status::invalid_state;
            auto &sess = *slot->transport.session;
            if (!sess.cpu.active || sess.quarantined)
                return hv_status::invalid_state;
            ept::run_permit permit;
            const auto admit = _ept_link.enter(cpu.eptp, permit);
            if (admit != hv_status::ok)
                return admit;
            struct running_guard {
                bool &running;
                ept::run_permit &permit;

                running_guard(bool &flag, ept::run_permit &admitted) noexcept
                    : running(flag), permit(admitted) { running = true; }
                ~running_guard() noexcept {
                    permit.release();
                    running = false;
                }
                running_guard(const running_guard &) = delete;
                running_guard &operator=(const running_guard &) = delete;
            } run_guard(cpu.running, permit);
            // A previous round's per-pCPU staging is not evidence for this
            // entry, including when hardware entry returns before capture.
            if (cpu._nested._active)
                _nested.invalidate_capture(static_cast<uint32_t>(cpu.pcpu_id));
            if (!permit.ready())
                return hv_status::invalid_state;
            pcpu::vmcs_ref current{};
            const auto sw_st = cpu.ensure_current_vmcs(*slot, true, &current);
            if (sw_st != hv_status::ok)
                return sw_st;
            const auto *event = !cpu._nested._active && cpu.has_pending_event ? &cpu.pending_event : nullptr;
            bool deferred_ext_irq = false;
            if (event && event->type == event_type::ext_irq && slot->has_vmcs_reader()) {
                uint64_t g_intr = 0u;
                uint64_t g_rflags = 0u;
                const bool blocked_if =
                    slot->read_vmcs(kVmcsGuestInterruptibility, g_intr) &&
                    slot->read_vmcs(kVmcsGuestRflags, g_rflags) &&
                    ((g_intr & 3u) != 0u || (g_rflags & UINT64_C(0x200)) == 0u);
                const uint32_t vec_cls = static_cast<uint32_t>(event->vector) >> 4;
                const uint32_t tpr_cls =
                    cpu.vapic_page_va ? (static_cast<const volatile uint8_t *>(cpu.vapic_page_va)[0x80u] >> 4) : 0u;
                const bool blocked_tpr = (cpu.vapic_page_va != nullptr) && (vec_cls <= tpr_cls);
                if (blocked_if || blocked_tpr) {
                    event = nullptr;
                    deferred_ext_irq = true;
                    (void)vmcs_codec::vmcs_write(sess.owner, 0x4016u, 0u);
                    if (blocked_if)
                        (void)cpu.write_controls_to_vmcs(sess.owner, cpu.controls, true, true);
                    if (blocked_tpr && cpu.vapic_page_va != nullptr)
                        (void)vmcs_codec::vmcs_write(sess.owner, 0x401cu, vec_cls);
                } else if (cpu.vapic_page_va != nullptr) {
                    const uint32_t cur_tpr = static_cast<const volatile uint8_t *>(cpu.vapic_page_va)[0x80u] >> 4;
                    const uint32_t raw_thr = static_cast<uint32_t>(cpu.tpr_threshold) & 0xfu;
                    const uint32_t req_thr = (raw_thr <= cur_tpr) ? raw_thr : 0u;
                    (void)vmcs_codec::vmcs_write(sess.owner, 0x401cu, req_thr);
                }
            } else if (!cpu._nested._active && cpu.vapic_page_va != nullptr) {
                const uint32_t cur_tpr = static_cast<const volatile uint8_t *>(cpu.vapic_page_va)[0x80u] >> 4;
                const uint32_t raw_thr = static_cast<uint32_t>(cpu.tpr_threshold) & 0xfu;
                const uint32_t req_thr = (raw_thr <= cur_tpr) ? raw_thr : 0u;
                (void)vmcs_codec::vmcs_write(sess.owner, 0x401cu, req_thr);
            }
            if (!slot->prepare(current, event))
                return hv_status::hw_fault;
            if (!cpu._nested._active && slot->transport.enter_native != nullptr && cpu.has_preempt_timer)
                (void)vmcs_codec::vmcs_write(sess.owner, kVmcsGuestPreemptTimer, UINT32_C(0x4000));
            void *const xctx = has_direct_enter ? slot->transport.run_ctx : cpu.native_ctx;
            hv_xstate host_xs{};
            if (use_xstate) {
                if (!slot->transport.xstate_save(xctx, &host_xs))
                    return hv_status::hw_fault;
                if (!slot->transport.xstate_load(xctx, &cpu.xstate, true)) {
                    if (!slot->transport.xstate_load(xctx, &host_xs, false)) {
                        sess.quarantined = true;
                        return hv_status::host_dirty;
                    }
                    return hv_status::hw_fault;
                }
            }
            constexpr uint32_t kRunMsrIds[6] = {
                kMsrStar, kMsrLstar, kMsrCstar, kMsrSfmask, kMsrKernelGsBase, kMsrTscAux,
            };
            uint64_t *const guest_msrs[6] = {
                &cpu.msr_star, &cpu.msr_lstar, &cpu.msr_cstar,
                &cpu.msr_sfmask, &cpu.msr_kernel_gs_base, &cpu.msr_tsc_aux,
            };
            uint64_t host_msrs[6]{};
            const bool use_hw_msr_list = use_msr && !cpu._nested._active &&
                                         slot->transport.enter_native != nullptr &&
                                         cpu.msr_entry_count == 0u && cpu.msr_exit_count == 0u &&
                                         cpu.msr_swap_pa != 0u && cpu.msr_swap_va != nullptr;
            if (use_hw_msr_list) {
                auto *guest_list = reinterpret_cast<hv_msr_swap_entry *>(cpu.msr_swap_va);
                auto *host_list =
                    reinterpret_cast<hv_msr_swap_entry *>(static_cast<unsigned char *>(cpu.msr_swap_va) + 2048u);
                if (!cpu.hw_msr_list_active) {
                    for (size_t i = 0; i < 6u; ++i) {
                        if (!slot->transport.read_msr(xctx, kRunMsrIds[i], &host_msrs[i])) {
                            if (use_xstate && !slot->transport.xstate_load(xctx, &host_xs, false)) {
                                sess.quarantined = true;
                                return hv_status::host_dirty;
                            }
                            return hv_status::hw_fault;
                        }
                        host_list[i] = {kRunMsrIds[i], 0u, host_msrs[i]};
                        guest_list[i] = {kRunMsrIds[i], 0u, *guest_msrs[i]};
                    }
                    if (!vmcs_codec::vmcs_write(sess.owner, kVmcsExitMsrStoreAddr, cpu.msr_swap_pa) ||
                        !vmcs_codec::vmcs_write(sess.owner, kVmcsEntryMsrLoadAddr, cpu.msr_swap_pa) ||
                        !vmcs_codec::vmcs_write(sess.owner, 0x2008u, cpu.msr_swap_pa + 2048u) ||
                        !vmcs_codec::vmcs_write(sess.owner, kVmcsExitMsrStoreCount, 6u) ||
                        !vmcs_codec::vmcs_write(sess.owner, 0x4010u, 6u) ||
                        !vmcs_codec::vmcs_write(sess.owner, kVmcsEntryMsrLoadCount, 6u)) {
                        if (use_xstate && !slot->transport.xstate_load(xctx, &host_xs, false)) {
                            sess.quarantined = true;
                            return hv_status::host_dirty;
                        }
                        return hv_status::hw_fault;
                    }
                    cpu.hw_msr_list_active = true;
                } else {
                    for (size_t i = 0; i < 6u; ++i)
                        guest_list[i].value = *guest_msrs[i];
                }
            } else if (use_msr) {
                for (size_t i = 0; i < 6u; ++i) {
                    if (!slot->transport.read_msr(xctx, kRunMsrIds[i], &host_msrs[i])) {
                        if (use_xstate && !slot->transport.xstate_load(xctx, &host_xs, false)) {
                            sess.quarantined = true;
                            return hv_status::host_dirty;
                        }
                        return hv_status::hw_fault;
                    }
                }
                for (size_t i = 0; i < 6u; ++i) {
                    if (!slot->transport.write_msr(xctx, kRunMsrIds[i], *guest_msrs[i])) {
                        bool dirty = false;
                        for (size_t j = 0; j < i; ++j) {
                            if (!slot->transport.write_msr(xctx, kRunMsrIds[j], host_msrs[j]))
                                dirty = true;
                        }
                        if (use_xstate && !slot->transport.xstate_load(xctx, &host_xs, false))
                            dirty = true;
                        if (dirty) {
                            sess.quarantined = true;
                            return hv_status::host_dirty;
                        }
                        return hv_status::hw_fault;
                    }
                }
            }
            uint64_t raw_reason = 0;
            pcpu::exit_fields fields{};
            uint32_t valid_fields = 0;
            {
                const auto entry = slot->enter(current, cpu.native_ctx, use_override ? enter_override : nullptr);
                if (entry != pcpu::entry_ret::returned) {
                    bool dirty = false;
                    if (use_msr && !use_hw_msr_list) {
                        for (size_t i = 0; i < 6u; ++i) {
                            if (!slot->transport.write_msr(xctx, kRunMsrIds[i], host_msrs[i]))
                                dirty = true;
                        }
                    }
                    if (use_xstate && !slot->transport.xstate_load(xctx, &host_xs, false))
                        dirty = true;
                    if (dirty)
                        sess.quarantined = true;
                    out_exit = {};
                    // The STEP recovery advances L1 only for an entry
                    // rejection, not a failed host-side preparation. Keep
                    // the old result for the borrowed boolean transport.
                    if (!dirty && (entry == pcpu::entry_ret::vmfail || entry == pcpu::entry_ret::rejected))
                        out_exit.valid_fields = kHvExitValidVmentryRejected;
                    return dirty ? hv_status::host_dirty : hv_status::hw_fault;
                }
                if (!cpu._nested._active && !deferred_ext_irq)
                    cpu.has_pending_event = false;
                bool captured_guest_msr = true;
                if (use_hw_msr_list) {
                    const auto *guest_list = reinterpret_cast<const hv_msr_swap_entry *>(cpu.msr_swap_va);
                    for (size_t i = 0; i < 6u; ++i)
                        *guest_msrs[i] = guest_list[i].value;
                } else if (use_msr) {
                    uint64_t cap[6]{};
                    for (size_t i = 0; i < 6u; ++i) {
                        if (!slot->transport.read_msr(xctx, kRunMsrIds[i], &cap[i])) {
                            captured_guest_msr = false;
                            break;
                        }
                    }
                    if (captured_guest_msr) {
                        for (size_t i = 0; i < 6u; ++i)
                            *guest_msrs[i] = cap[i];
                    }
                    bool restored_host_msr = true;
                    for (size_t i = 0; i < 6u; ++i) {
                        if (!slot->transport.write_msr(xctx, kRunMsrIds[i], host_msrs[i]))
                            restored_host_msr = false;
                    }
                    if (!restored_host_msr) {
                        sess.quarantined = true;
                        if (use_xstate && !slot->transport.xstate_load(xctx, &host_xs, false))
                            sess.quarantined = true;
                        return hv_status::host_dirty;
                    }
                }
                if (use_xstate) {
                    hv_xstate guest_xs = cpu.xstate;
                    const bool captured_guest_xs = slot->transport.xstate_save(xctx, &guest_xs);
                    if (captured_guest_xs) {
                        for (size_t i = 0; i < kHvXstateFxsaveBytes; ++i)
                            cpu.xstate.fxsave[i] = guest_xs.fxsave[i];
                        cpu.xstate.xstate_bv = guest_xs.xstate_bv;
                        if ((cpu.xstate_required_mask & kHvXstateCapXcr0) != 0u && guest_xs.xcr0 != 0u)
                            cpu.xstate.xcr0 = guest_xs.xcr0;
                    }
                    const bool restored_host_xs = slot->transport.xstate_load(xctx, &host_xs, false);
                    if (!restored_host_xs) {
                        sess.quarantined = true;
                        return hv_status::host_dirty;
                    }
                    if (!captured_guest_xs || !captured_guest_msr)
                        return hv_status::hw_fault;
                } else if (!captured_guest_msr) {
                    return hv_status::hw_fault;
                }

                const auto exit = slot->read_exit(raw_reason);
                if (exit == pcpu::exit_ret::read_fault)
                    return hv_status::hw_fault;
                const bool vmentry_failed = exit == pcpu::exit_ret::entry_failure;
                // A completed hardware entry and a fresh exit reason with
                // VM-entry failure clear are the proof. Commit before a local
                // EPT02 refill or any later exit processing can hide this turn.
                if (_nested.active() && !vmentry_failed && !_nested.confirm_hardware_entry())
                    return hv_status::hw_fault;
                if (!slot->read_exit_fields(fields))
                    return hv_status::hw_fault;
                valid_fields |= fields.valid;
                const bool has_insn_info = (fields.valid & kHvExitValidInsnInfo) != 0u;
                const bool has_guest_linear = (fields.valid & kHvExitValidGuestLinear) != 0u;
                const bool has_guest_phys = (fields.valid & kHvExitValidGuestPhys) != 0u;
                const bool has_intr_info = (fields.valid & kHvExitValidIntrInfo) != 0u;
                const bool has_intr_err = (fields.valid & kHvExitValidIntrErr) != 0u;
                const bool has_idt_vec_info = (fields.valid & kHvExitValidIdtVecInfo) != 0u;
                const bool has_idt_vec_err = (fields.valid & kHvExitValidIdtVecErr) != 0u;
                const uint32_t exit_basic_reason = static_cast<uint32_t>(raw_reason & 0xffffu);
                if (!has_insn_info &&
                    ((exit_basic_reason >= 18u && exit_basic_reason <= 27u) ||
                     exit_basic_reason == 50u || exit_basic_reason == 53u ||
                     (exit_basic_reason == 30u && (fields.qual & 16u) != 0u))) {
                    return hv_status::hw_fault;
                }
                if (!has_guest_linear && exit_basic_reason == 30u && (fields.qual & 16u) != 0u)
                    return hv_status::hw_fault;
                if ((exit_basic_reason == 48u || exit_basic_reason == 49u) && !has_guest_phys)
                    return hv_status::hw_fault;
                if (exit_basic_reason == 48u && (fields.qual & (UINT64_C(1) << 7)) != 0u && !has_guest_linear)
                    return hv_status::hw_fault;
                if (cpu._nested._active && !vmentry_failed) {
                    if (!has_intr_info || !has_idt_vec_info)
                        return hv_status::hw_fault;
                    if ((fields.intr_info & (UINT64_C(1) << 31)) != 0u &&
                        (fields.intr_info & (UINT64_C(1) << 11)) != 0u && !has_intr_err)
                        return hv_status::hw_fault;
                    if ((fields.idt_info & (UINT64_C(1) << 31)) != 0u &&
                        (fields.idt_info & (UINT64_C(1) << 11)) != 0u && !has_idt_vec_err)
                        return hv_status::hw_fault;
                }
                if (cpu._nested._active && !vmentry_failed &&
                    (exit_basic_reason == 48u || exit_basic_reason == 49u) &&
                    refill_ept02(permit, fields.qual, fields.guest_phys)) {
                    out_exit = {};
                    out_exit.reason = exit_reason::none;
                    out_exit.guest_phys = fields.guest_phys;
                    out_exit.valid_fields = kHvExitValidGuestPhys;
                    return hv_status::ok;
                }
                if (!cpu._nested._active) {
                    if (!vmentry_failed && slot->transport.enter_native != nullptr && has_idt_vec_info &&
                        (fields.idt_info & (UINT64_C(1) << 31)) != 0u) {
                        const uint32_t itype = static_cast<uint32_t>((fields.idt_info >> 8) & 7u);
                        hv_event reinj{};
                        reinj.vector = static_cast<uint8_t>(fields.idt_info & 0xffu);
                        bool mapped = true;
                        if (itype == 0u)
                            reinj.type = event_type::ext_irq;
                        else if (itype == 2u)
                            reinj.type = event_type::nmi;
                        else if (itype == 3u)
                            reinj.type = event_type::hw_exception;
                        else if (itype == 4u)
                            reinj.type = event_type::sw_interrupt;
                        else
                            mapped = false;
                        if (mapped) {
                            reinj.has_error_code = (fields.idt_info & (UINT64_C(1) << 11)) != 0u;
                            reinj.error_code = reinj.has_error_code ? static_cast<uint32_t>(fields.idt_err) : 0u;
                            reinj.insn_len = (itype == 4u) ? static_cast<uint32_t>(fields.insn_len) : 0u;
                            cpu.pending_event = reinj;
                            cpu.has_pending_event = true;
                        }
                    }
                    vmcs_codec::sync_gprs_from_native(cpu.gprs, cpu.native_gpr);
                    bool fresh_progress = false;
                    bool snapped = false;
                    const bool native_fast_regs =
                        !vmentry_failed && has_native_enter && !has_direct_enter && !use_override &&
                        (exit_basic_reason == 1u || exit_basic_reason == 7u || exit_basic_reason == 10u ||
                         exit_basic_reason == 12u || exit_basic_reason == 40u || exit_basic_reason == 52u ||
                         (exit_basic_reason == 30u && (fields.qual & 16u) == 0u));
                    const bool native_fast_ept =
                        !vmentry_failed && has_native_enter && !has_direct_enter && !use_override &&
                        exit_basic_reason == 48u;
                    if (native_fast_regs || native_fast_ept) {
                        uint64_t v = 0u;
                        const bool got_rip = slot->read_vmcs(kVmcsGuestRip, v);
                        if (got_rip) cpu.gprs.rip = v;
                        const bool got_rsp = slot->read_vmcs(kVmcsGuestRsp, v);
                        if (got_rsp) cpu.gprs.rsp = v;
                        const bool got_rflags = slot->read_vmcs(kVmcsGuestRflags, v);
                        if (got_rflags) cpu.gprs.rflags = v;
                        if (native_fast_ept) {
                            if (slot->read_vmcs(kVmcsGuestCr0, v)) cpu.sregs.cr0 = v;
                            if (slot->read_vmcs(kVmcsGuestCr3, v)) cpu.sregs.cr3 = v;
                            if (slot->read_vmcs(kVmcsGuestCr4, v)) cpu.sregs.cr4 = v;
                            if (slot->read_vmcs(kVmcsGuestEfer, v)) cpu.sregs.efer = v;
                            (void)vmcs_codec::read_seg_from_vmcs(*slot, kVmcsGuestCsSel, kVmcsGuestCsBase,
                                                                 kVmcsGuestCsLimit, kVmcsGuestCsAr,
                                                                 cpu.sregs.cs, false);
                        }
                        fresh_progress = got_rip && got_rsp && got_rflags;
                        snapped = fresh_progress;
                    } else {
                        snapped = (cpu).snapshot_live_vmcs(*slot, false, &fresh_progress);
                    }
                    // Only the normal native entry contract saves the current
                    // accumulator into native_gpr, and a weak VMCS snapshot
                    // succeeding alone is not proof that RIP was read.
                    if (!vmentry_failed && exit_basic_reason == 30u && (fields.qual & 16u) == 0u &&
                        has_native_enter && !has_direct_enter && !use_override && cpu.native_gpr &&
                        snapped && fresh_progress)
                        valid_fields |= kHvExitValidScalarPioRegs;
                } else {
                    capture_exit(*slot, vmentry_failed);
                }
            }

            out_exit.reason = to_exit_reason(raw_reason);
            out_exit.qual = fields.qual;
            out_exit.insn_len = static_cast<uint32_t>(fields.insn_len);
            out_exit.insn_info = static_cast<uint32_t>(fields.insn_info);
            out_exit.guest_linear = fields.guest_linear;
            out_exit.guest_phys = fields.guest_phys;
            out_exit.raw_reason = static_cast<uint32_t>(raw_reason);
            out_exit.exit_intr_info = static_cast<uint32_t>(fields.intr_info);
            out_exit.exit_intr_err = static_cast<uint32_t>(fields.intr_err);
            out_exit.idt_vec_info = static_cast<uint32_t>(fields.idt_info);
            out_exit.idt_vec_err = static_cast<uint32_t>(fields.idt_err);
            out_exit.valid_fields = valid_fields;
            if (!cpu._nested._active)
                out_exit.translated_data_kind = translated_ept_data(out_exit);
            return hv_status::ok;
        }



    }  // namespace vmx

}  // namespace syle
