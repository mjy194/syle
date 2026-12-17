#include "vmx_backend.hpp"

#include "vmx_probe.hpp"
#include "vmx_session.hpp"
#include "nested/nested_ept_sparse.h"
#include "nested/l2_config.hpp"

extern "C" {
#include "hw/host.h"
#include "hw/host_state.h"
}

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
                case 48u:
                case 49u:
                    return exit_reason::ept_npt_violation;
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

        hv_mmu_rc to_mmu_rc(hv_ept_result r) noexcept {
            switch (r) {
                case HV_EPT_OK: return hv_mmu_rc::ok;
                case HV_EPT_INVALID: return hv_mmu_rc::inval;
                case HV_EPT_CONFLICT: return hv_mmu_rc::conflict;
                case HV_EPT_ABSENT: return hv_mmu_rc::miss;
                case HV_EPT_RESOURCE: return hv_mmu_rc::oom;
                default: return hv_mmu_rc::fail;
            }
        }
    }  // namespace

    namespace vmx {

        namespace {
            constexpr uint32_t kMsrStar = 0xc0000081u;
            constexpr uint32_t kMsrLstar = 0xc0000082u;
            constexpr uint32_t kMsrCstar = 0xc0000083u;
            constexpr uint32_t kMsrSfmask = 0xc0000084u;
            constexpr uint32_t kMsrKernelGsBase = 0xc0000102u;
            constexpr uint32_t kMsrTscAux = 0xc0000103u;
            constexpr uint32_t kMsrPat = 0x00000277u;
            constexpr uint32_t kMsrApicBase = 0x0000001bu;
            constexpr uint32_t kMsrSysenterCs = 0x00000174u;
            constexpr uint32_t kMsrSysenterEsp = 0x00000175u;
            constexpr uint32_t kMsrSysenterEip = 0x00000176u;

            constexpr uint32_t kMsrVmxBasic = 0x00000480u;
            constexpr uint32_t kMsrVmxPinbasedCtls = 0x00000481u;
            constexpr uint32_t kMsrVmxProcbasedCtls = 0x00000482u;
            constexpr uint32_t kMsrVmxExitCtls = 0x00000483u;
            constexpr uint32_t kMsrVmxEntryCtls = 0x00000484u;
            constexpr uint32_t kMsrVmxProcbasedCtls2 = 0x0000048bu;
            constexpr uint32_t kMsrVmxTruePinbasedCtls = 0x0000048du;
            constexpr uint32_t kMsrVmxTrueProcbasedCtls = 0x0000048eu;
            constexpr uint32_t kMsrVmxTrueExitCtls = 0x0000048fu;
            constexpr uint32_t kMsrVmxTrueEntryCtls = 0x00000490u;

            constexpr uint32_t kVmcsMsrBitmapAddr = 0x2004u;
            constexpr uint32_t kVmcsExitMsrStoreAddr = 0x2006u;
            constexpr uint32_t kVmcsEntryMsrLoadAddr = 0x200au;
            constexpr uint32_t kVmcsEptp = 0x201au;
            constexpr uint32_t kVmcsLinkPtr = 0x2800u;
            constexpr uint32_t kVmcsPinControls = 0x4000u;
            constexpr uint32_t kVmcsExceptionBitmap = 0x4004u;
            constexpr uint32_t kVmcsExitControls = 0x400cu;
            constexpr uint32_t kVmcsEntryControls = 0x4012u;
            constexpr uint32_t kVmcsGuestInterruptibility = 0x4824u;
            constexpr uint32_t kVmcsGuestActivityState = 0x4826u;
            constexpr uint32_t kVmcsCr0Mask = 0x6000u;
            constexpr uint32_t kVmcsCr4Mask = 0x6002u;
            constexpr uint32_t kVmcsCr0ReadShadow = 0x6004u;
            constexpr uint32_t kVmcsCr4ReadShadow = 0x6006u;
            constexpr uint32_t kVmcsExitMsrStoreCount = 0x400eu;
            constexpr uint32_t kVmcsEntryMsrLoadCount = 0x4014u;
            constexpr uint32_t kVmcsExitGuestPhys = 0x2400u;
            constexpr uint32_t kVmcsGuestPat = 0x2804u;
            constexpr uint32_t kVmcsGuestEfer = 0x2806u;
            constexpr uint32_t kVmcsPrimaryControls = 0x4002u;
            constexpr uint32_t kVmcsEntryIntrInfo = 0x4016u;
            constexpr uint32_t kVmcsEntryErrCode = 0x4018u;
            constexpr uint32_t kVmcsEntryInsnLen = 0x401au;
            constexpr uint32_t kVmcsSecondaryControls = 0x401eu;
            constexpr uint32_t kVmcsExitReason = 0x4402u;
            constexpr uint32_t kVmcsExitIntrInfo = 0x4404u;
            constexpr uint32_t kVmcsExitIntrErr = 0x4406u;
            constexpr uint32_t kVmcsIdtVecInfo = 0x4408u;
            constexpr uint32_t kVmcsIdtVecErr = 0x440au;
            constexpr uint32_t kVmcsExitInsnLen = 0x440cu;
            constexpr uint32_t kVmcsExitInsnInfo = 0x440eu;
            constexpr uint32_t kVmcsGuestEsLimit = 0x4800u;
            constexpr uint32_t kVmcsGuestCsLimit = 0x4802u;
            constexpr uint32_t kVmcsGuestSsLimit = 0x4804u;
            constexpr uint32_t kVmcsGuestDsLimit = 0x4806u;
            constexpr uint32_t kVmcsGuestFsLimit = 0x4808u;
            constexpr uint32_t kVmcsGuestGsLimit = 0x480au;
            constexpr uint32_t kVmcsGuestLdtrLimit = 0x480cu;
            constexpr uint32_t kVmcsGuestTrLimit = 0x480eu;
            constexpr uint32_t kVmcsGuestGdtrLimit = 0x4810u;
            constexpr uint32_t kVmcsGuestIdtrLimit = 0x4812u;
            constexpr uint32_t kVmcsGuestEsAr = 0x4814u;
            constexpr uint32_t kVmcsGuestCsAr = 0x4816u;
            constexpr uint32_t kVmcsGuestSsAr = 0x4818u;
            constexpr uint32_t kVmcsGuestDsAr = 0x481au;
            constexpr uint32_t kVmcsGuestFsAr = 0x481cu;
            constexpr uint32_t kVmcsGuestGsAr = 0x481eu;
            constexpr uint32_t kVmcsGuestLdtrAr = 0x4820u;
            constexpr uint32_t kVmcsGuestTrAr = 0x4822u;
            constexpr uint32_t kVmcsGuestSysenterCs = 0x482au;
            constexpr uint32_t kVmcsGuestPreemptTimer = 0x482eu;
            constexpr uint32_t kVmcsGuestEsSel = 0x0800u;
            constexpr uint32_t kVmcsGuestCsSel = 0x0802u;
            constexpr uint32_t kVmcsGuestSsSel = 0x0804u;
            constexpr uint32_t kVmcsGuestDsSel = 0x0806u;
            constexpr uint32_t kVmcsGuestFsSel = 0x0808u;
            constexpr uint32_t kVmcsGuestGsSel = 0x080au;
            constexpr uint32_t kVmcsGuestLdtrSel = 0x080cu;
            constexpr uint32_t kVmcsGuestTrSel = 0x080eu;
            constexpr uint32_t kVmcsExitQual = 0x6400u;
            constexpr uint32_t kVmcsExitGuestLinear = 0x640au;
            constexpr uint32_t kVmcsGuestCr0 = 0x6800u;
            constexpr uint32_t kVmcsGuestCr3 = 0x6802u;
            constexpr uint32_t kVmcsGuestCr4 = 0x6804u;
            constexpr uint32_t kVmcsGuestEsBase = 0x6806u;
            constexpr uint32_t kVmcsGuestCsBase = 0x6808u;
            constexpr uint32_t kVmcsGuestSsBase = 0x680au;
            constexpr uint32_t kVmcsGuestDsBase = 0x680cu;
            constexpr uint32_t kVmcsGuestFsBase = 0x680eu;
            constexpr uint32_t kVmcsGuestGsBase = 0x6810u;
            constexpr uint32_t kVmcsGuestLdtrBase = 0x6812u;
            constexpr uint32_t kVmcsGuestTrBase = 0x6814u;
            constexpr uint32_t kVmcsGuestGdtrBase = 0x6816u;
            constexpr uint32_t kVmcsGuestIdtrBase = 0x6818u;
            constexpr uint32_t kVmcsGuestDr7 = 0x681au;
            constexpr uint32_t kVmcsGuestRsp = 0x681cu;
            constexpr uint32_t kVmcsGuestRip = 0x681eu;
            constexpr uint32_t kVmcsGuestRflags = 0x6820u;
            constexpr uint32_t kVmcsGuestSysenterEsp = 0x6824u;
            constexpr uint32_t kVmcsGuestSysenterEip = 0x6826u;

            constexpr size_t kMaxEptSpaces = 16;
            constexpr size_t kMaxEptPagesPerSpace = 128;

            struct spin_lock {
                    uint8_t locked{};

                    void lock() noexcept {
                        while (__atomic_exchange_n(&locked, static_cast<uint8_t>(1u), __ATOMIC_ACQUIRE) != 0u) {
#if defined(__x86_64__) || defined(__i386__)
                            __builtin_ia32_pause();
#endif
                        }
                    }

                    void unlock() noexcept {
                        __atomic_store_n(&locked, static_cast<uint8_t>(0u), __ATOMIC_RELEASE);
                    }
            };

            struct spin_guard {
                    spin_lock &lk;

                    explicit spin_guard(spin_lock &in_lk) noexcept : lk(in_lk) { lk.lock(); }
                    ~spin_guard() noexcept { lk.unlock(); }
                    spin_guard(const spin_guard &) = delete;
                    spin_guard &operator=(const spin_guard &) = delete;
            };

            struct pcpu_slot {
                    static constexpr uint8_t kStateFree = 0u;
                    static constexpr uint8_t kStateRegistered = 1u;

                    uint8_t state{};
                    uint8_t ctrl_busy{};
                    bool permanent_quarantine{};
                    uint32_t active_vcpus{};
                    uint32_t uncleared_vmcs{};
                    uint32_t owned_vmcs{};
                    backend::pcpu_transport transport{};
            };

            struct l2_sync_staging {
                    hv_nested_l2_config cfg{};
                    hv_gprs captured_gprs{};
                    hv_sregs captured_sregs{};
                    uint32_t captured_activity{};
                    uint32_t captured_interruptibility{};
                    const backend::cpu_state *captured_cpu{};
                    uint64_t captured_vmcs02{};
                    bool has_captured{};
            };
            constinit spin_lock g_pcpu_table_lock{};
            constinit pcpu_slot g_pcpus[backend::kMaxPcpus]{};
            constinit l2_sync_staging g_l2_sync[backend::kMaxPcpus]{};

            struct l2_ept02_slot {
                    nested_ept_sparse tree{};
                    uint64_t eptp12{};
                    bool active{};
                    backend::cpu_state *owner{};
            };
            constinit l2_ept02_slot g_l2_ept02[backend::kMaxPcpus]{};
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

            pcpu_slot *find_registered_pcpu(int32_t pcpu_id) noexcept {
                if (pcpu_id < 0 || static_cast<size_t>(pcpu_id) >= backend::kMaxPcpus)
                    return nullptr;
                auto &slot = g_pcpus[static_cast<size_t>(pcpu_id)];
                return __atomic_load_n(&slot.state, __ATOMIC_ACQUIRE) == pcpu_slot::kStateRegistered &&
                               slot.transport.session
                           ? &slot
                           : nullptr;
            }

            bool vmcs_write(const lvh_ops &ops, uint32_t field, uint64_t val) noexcept {
                return ops.vmwrite && ops.vmwrite(ops.context, field, val);
            }

            bool write_seg(const lvh_ops &ops, uint32_t sel_f, uint32_t base_f, uint32_t lim_f, uint32_t ar_f,
                           const hv_seg &s) noexcept {
                return vmcs_write(ops, sel_f, s.selector) && vmcs_write(ops, base_f, s.base) &&
                       vmcs_write(ops, lim_f, s.limit) && vmcs_write(ops, ar_f, s.attr);
            }

            bool write_regs_to_vmcs(const lvh_ops &ops, const hv_gprs &g) noexcept {
                return vmcs_write(ops, kVmcsGuestRip, g.rip) && vmcs_write(ops, kVmcsGuestRsp, g.rsp) &&
                       vmcs_write(ops, kVmcsGuestRflags, g.rflags);
            }

            bool write_sregs_to_vmcs(const lvh_ops &ops, const hv_sregs &s) noexcept {
                return write_seg(ops, kVmcsGuestCsSel, kVmcsGuestCsBase, kVmcsGuestCsLimit, kVmcsGuestCsAr, s.cs) &&
                       write_seg(ops, kVmcsGuestDsSel, kVmcsGuestDsBase, kVmcsGuestDsLimit, kVmcsGuestDsAr, s.ds) &&
                       write_seg(ops, kVmcsGuestEsSel, kVmcsGuestEsBase, kVmcsGuestEsLimit, kVmcsGuestEsAr, s.es) &&
                       write_seg(ops, kVmcsGuestFsSel, kVmcsGuestFsBase, kVmcsGuestFsLimit, kVmcsGuestFsAr, s.fs) &&
                       write_seg(ops, kVmcsGuestGsSel, kVmcsGuestGsBase, kVmcsGuestGsLimit, kVmcsGuestGsAr, s.gs) &&
                       write_seg(ops, kVmcsGuestSsSel, kVmcsGuestSsBase, kVmcsGuestSsLimit, kVmcsGuestSsAr, s.ss) &&
                       write_seg(ops, kVmcsGuestTrSel, kVmcsGuestTrBase, kVmcsGuestTrLimit, kVmcsGuestTrAr, s.tr) &&
                       write_seg(ops, kVmcsGuestLdtrSel, kVmcsGuestLdtrBase, kVmcsGuestLdtrLimit, kVmcsGuestLdtrAr,
                                 s.ldtr) &&
                       vmcs_write(ops, kVmcsGuestGdtrBase, s.gdt_base) &&
                       vmcs_write(ops, kVmcsGuestGdtrLimit, s.gdt_limit) &&
                       vmcs_write(ops, kVmcsGuestIdtrBase, s.idt_base) &&
                       vmcs_write(ops, kVmcsGuestIdtrLimit, s.idt_limit) &&
                       vmcs_write(ops, kVmcsGuestCr0, s.cr0) && vmcs_write(ops, kVmcsGuestCr3, s.cr3) &&
                       vmcs_write(ops, kVmcsGuestCr4, s.cr4) && vmcs_write(ops, kVmcsGuestEfer, s.efer) &&
                       vmcs_write(ops, kVmcsGuestDr7, s.dr7) &&
                       vmcs_write(ops, kVmcsGuestSysenterCs, s.sysenter_cs) &&
                       vmcs_write(ops, kVmcsGuestSysenterEsp, s.sysenter_esp) &&
                       vmcs_write(ops, kVmcsGuestSysenterEip, s.sysenter_eip);
            }

            uint32_t encode_entry_intr_info(const hv_event &ev) noexcept {
                uint32_t intr_type = 0u;
                switch (ev.type) {
                    case event_type::ext_irq: intr_type = 0u; break;
                    case event_type::nmi: intr_type = 2u; break;
                    case event_type::hw_exception: intr_type = 3u; break;
                    case event_type::sw_interrupt: intr_type = 4u; break;
                }
                uint32_t info = (UINT32_C(1) << 31) | (intr_type << 8) | ev.vector;
                if (ev.has_error_code)
                    info |= (UINT32_C(1) << 11);
                return info;
            }

            bool write_event_to_vmcs(const lvh_ops &ops, const hv_event &ev) noexcept {
                if (!vmcs_write(ops, kVmcsEntryIntrInfo, encode_entry_intr_info(ev)))
                    return false;
                if (ev.has_error_code && !vmcs_write(ops, kVmcsEntryErrCode, ev.error_code))
                    return false;
                if (ev.type == event_type::sw_interrupt && !vmcs_write(ops, kVmcsEntryInsnLen, ev.insn_len))
                    return false;
                return true;
            }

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
                if (ctrl.enable_apicv)
                    secondary |= UINT32_C(1) << 0;
            }

            void apply_managed_controls(uint32_t &primary, uint32_t &secondary, const hv_cpu_controls &ctrl,
                                        bool irq_window) noexcept {
                primary &= ~kManagedPrimaryControlMask;
                if (irq_window)
                    primary |= UINT32_C(1) << 2;
                apply_controls_only(primary, secondary, ctrl);
            }

            void compute_effective_controls(const backend::cpu_state &cpu, const hv_cpu_controls &ctrl,
                                            bool irq_window, bool update_managed, uint32_t &primary,
                                            uint32_t &secondary) noexcept {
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

            uint32_t adjust_vmx_control(const lvh_ops &ops, uint32_t msr, uint32_t true_msr,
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

            bool write_controls_to_vmcs(const lvh_ops &ops, const backend::cpu_state &cpu,
                                        const hv_cpu_controls &ctrl, bool irq_window,
                                        bool update_managed = false) noexcept {
                uint32_t primary = 0u;
                uint32_t secondary = 0u;
                compute_effective_controls(cpu, ctrl, irq_window, update_managed, primary, secondary);
                if (!cpu.has_raw_controls && (cpu.sregs.cr0 & 1u) == 0u)
                    secondary |= UINT32_C(1) << 7;  // Unrestricted Guest for real-mode boot
                if (ctrl.intercept_msr && cpu.msr_bitmap_pa != 0u) {
                    if (!vmcs_write(ops, kVmcsMsrBitmapAddr, cpu.msr_bitmap_pa))
                        return false;
                    primary |= UINT32_C(1) << 28;
                } else {
                    primary &= ~(UINT32_C(1) << 28);
                }
                const uint32_t eff_primary =
                    adjust_vmx_control(ops, kMsrVmxProcbasedCtls, kMsrVmxTrueProcbasedCtls, primary);
                const uint32_t eff_secondary =
                    adjust_vmx_control(ops, kMsrVmxProcbasedCtls2, 0u, secondary);
                return vmcs_write(ops, kVmcsPrimaryControls, eff_primary) &&
                       vmcs_write(ops, kVmcsSecondaryControls, eff_secondary);
            }

            bool write_msr_swap_to_vmcs(const lvh_ops &ops, const backend::cpu_state &cpu) noexcept {
                const uint64_t entry_addr = cpu.msr_entry_count ? cpu.msr_swap_pa : 0u;
                const uint64_t exit_addr = cpu.msr_exit_count ? (cpu.msr_swap_pa + 2048u) : 0u;
                return vmcs_write(ops, kVmcsEntryMsrLoadAddr, entry_addr) &&
                       vmcs_write(ops, kVmcsEntryMsrLoadCount, cpu.msr_entry_count) &&
                       vmcs_write(ops, kVmcsExitMsrStoreAddr, exit_addr) &&
                       vmcs_write(ops, kVmcsExitMsrStoreCount, cpu.msr_exit_count);
            }

            bool write_host_state_to_vmcs(const lvh_ops &ops, const lvh_host &h) noexcept {
                if (h.cs == 0u)
                    return true;
                return vmcs_write(ops, 0x0c00u, h.es) &&
                       vmcs_write(ops, 0x0c02u, h.cs) &&
                       vmcs_write(ops, 0x0c04u, h.ss) &&
                       vmcs_write(ops, 0x0c06u, h.ds) &&
                       vmcs_write(ops, 0x0c08u, h.fs) &&
                       vmcs_write(ops, 0x0c0au, h.gs) &&
                       vmcs_write(ops, 0x0c0cu, h.tr) &&
                       vmcs_write(ops, 0x4c00u, h.sysenter_cs) &&
                       vmcs_write(ops, 0x2c00u, h.pat) &&
                       vmcs_write(ops, 0x2c02u, h.efer) &&
                       vmcs_write(ops, 0x6c00u, h.cr0) &&
                       vmcs_write(ops, 0x6c02u, h.cr3) &&
                       vmcs_write(ops, 0x6c04u, h.cr4) &&
                       vmcs_write(ops, 0x6c06u, h.fs_base) &&
                       vmcs_write(ops, 0x6c08u, h.gs_base) &&
                       vmcs_write(ops, 0x6c0au, h.tr_base) &&
                       vmcs_write(ops, 0x6c0cu, h.gdt_base) &&
                       vmcs_write(ops, 0x6c0eu, h.idt_base) &&
                       vmcs_write(ops, 0x6c10u, h.sysenter_esp) &&
                       vmcs_write(ops, 0x6c12u, h.sysenter_eip);
            }

            bool vmcs_read_u64(const pcpu_slot &slot, uint32_t field, uint64_t &out) noexcept {
                uint64_t v = 0;
                if (!slot.transport.vmread || !slot.transport.vmread(slot.transport.run_ctx, field, &v))
                    return false;
                out = v;
                return true;
            }

            bool read_seg_from_vmcs(const pcpu_slot &slot, uint32_t sel_f, uint32_t base_f, uint32_t lim_f,
                                    uint32_t ar_f, hv_seg &s, bool strict) noexcept {
                uint64_t v = 0;
                if (vmcs_read_u64(slot, sel_f, v))
                    s.selector = static_cast<uint16_t>(v);
                else if (strict)
                    return false;
                if (vmcs_read_u64(slot, base_f, v))
                    s.base = v;
                else if (strict)
                    return false;
                if (vmcs_read_u64(slot, lim_f, v))
                    s.limit = static_cast<uint32_t>(v);
                else if (strict)
                    return false;
                if (vmcs_read_u64(slot, ar_f, v))
                    s.attr = static_cast<uint32_t>(v);
                else if (strict)
                    return false;
                return true;
            }

            bool snapshot_live_vmcs(const pcpu_slot &slot, backend::cpu_state &cpu, bool strict,
                                    bool *fresh_progress = nullptr) noexcept {
                if (fresh_progress)
                    *fresh_progress = false;
                if (!slot.transport.vmread)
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
                    return vmcs_read_u64(slot, field, out);
                };
                uint64_t v = 0;
                const bool got_rip = rd(kVmcsGuestRip, v);
                if (got_rip) gprs.rip = v; else if (strict) return false;
                const bool got_rsp = rd(kVmcsGuestRsp, v);
                if (got_rsp) gprs.rsp = v; else if (strict) return false;
                const bool got_rflags = rd(kVmcsGuestRflags, v);
                if (got_rflags) gprs.rflags = v; else if (strict) return false;
                if (rd(kVmcsGuestPat, v)) msr_pat = v; else if (strict) return false;
                if (!read_seg_from_vmcs(slot, kVmcsGuestCsSel, kVmcsGuestCsBase, kVmcsGuestCsLimit, kVmcsGuestCsAr,
                                        sregs.cs, strict))
                    return false;
                if (!read_seg_from_vmcs(slot, kVmcsGuestDsSel, kVmcsGuestDsBase, kVmcsGuestDsLimit, kVmcsGuestDsAr,
                                        sregs.ds, strict))
                    return false;
                if (!read_seg_from_vmcs(slot, kVmcsGuestEsSel, kVmcsGuestEsBase, kVmcsGuestEsLimit, kVmcsGuestEsAr,
                                        sregs.es, strict))
                    return false;
                if (!read_seg_from_vmcs(slot, kVmcsGuestFsSel, kVmcsGuestFsBase, kVmcsGuestFsLimit, kVmcsGuestFsAr,
                                        sregs.fs, strict))
                    return false;
                if (!read_seg_from_vmcs(slot, kVmcsGuestGsSel, kVmcsGuestGsBase, kVmcsGuestGsLimit, kVmcsGuestGsAr,
                                        sregs.gs, strict))
                    return false;
                if (!read_seg_from_vmcs(slot, kVmcsGuestSsSel, kVmcsGuestSsBase, kVmcsGuestSsLimit, kVmcsGuestSsAr,
                                        sregs.ss, strict))
                    return false;
                if (!read_seg_from_vmcs(slot, kVmcsGuestTrSel, kVmcsGuestTrBase, kVmcsGuestTrLimit, kVmcsGuestTrAr,
                                        sregs.tr, strict))
                    return false;
                if (!read_seg_from_vmcs(slot, kVmcsGuestLdtrSel, kVmcsGuestLdtrBase, kVmcsGuestLdtrLimit,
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

            bool sync_full_vmcs(const lvh_ops &ops, const lvh_host &host, const backend::cpu_state &cpu) noexcept {
                if (!write_host_state_to_vmcs(ops, host))
                    return false;
                if (!vmcs_write(ops, kVmcsLinkPtr, UINT64_MAX))
                    return false;
                const uint32_t pin_ctls =
                    adjust_vmx_control(ops, kMsrVmxPinbasedCtls, kMsrVmxTruePinbasedCtls, 0u);
                const uint32_t exit_desired =
                    (UINT32_C(1) << 9) | (UINT32_C(1) << 15) | (UINT32_C(1) << 18) | (UINT32_C(1) << 20);
                const uint32_t exit_ctls =
                    adjust_vmx_control(ops, kMsrVmxExitCtls, kMsrVmxTrueExitCtls, exit_desired);
                uint32_t entry_desired = (UINT32_C(1) << 14) | (UINT32_C(1) << 15);
                if ((cpu.sregs.efer & (UINT64_C(1) << 10)) != 0u)
                    entry_desired |= (UINT32_C(1) << 9);  // IA-32e mode guest
                const uint32_t entry_ctls =
                    adjust_vmx_control(ops, kMsrVmxEntryCtls, kMsrVmxTrueEntryCtls, entry_desired);
                if (!vmcs_write(ops, kVmcsPinControls, pin_ctls) ||
                    !vmcs_write(ops, kVmcsExceptionBitmap, 0u) ||
                    !vmcs_write(ops, kVmcsExitControls, exit_ctls) ||
                    !vmcs_write(ops, kVmcsEntryControls, entry_ctls) ||
                    !vmcs_write(ops, kVmcsGuestActivityState, 0u) ||
                    !vmcs_write(ops, kVmcsGuestInterruptibility, 0u) ||
                    !vmcs_write(ops, kVmcsCr0Mask, 0u) ||
                    !vmcs_write(ops, kVmcsCr4Mask, 0u) ||
                    !vmcs_write(ops, kVmcsCr0ReadShadow, cpu.sregs.cr0) ||
                    !vmcs_write(ops, kVmcsCr4ReadShadow, cpu.sregs.cr4))
                    return false;
                if (!vmcs_write(ops, kVmcsEptp, cpu.eptp))
                    return false;
                if (!vmcs_write(ops, kVmcsGuestPat, cpu.msr_pat))
                    return false;
                if (!write_regs_to_vmcs(ops, cpu.gprs))
                    return false;
                if (!write_sregs_to_vmcs(ops, cpu.sregs))
                    return false;
                if (!write_controls_to_vmcs(ops, cpu, cpu.controls, cpu.irq_window, false))
                    return false;
                if (!write_msr_swap_to_vmcs(ops, cpu))
                    return false;
                if (cpu.has_pending_event && !write_event_to_vmcs(ops, cpu.pending_event))
                    return false;
                return true;
            }

            struct ept_page_entry {
                    uint64_t hpa{};
                    void *va{};
                    bool live{};
            };

            struct ept_space_slot {
                    static constexpr uint8_t kStateFree = 0u;
                    static constexpr uint8_t kStateClaiming = 1u;
                    static constexpr uint8_t kStateActive = 2u;
                    static constexpr uint8_t kStateClosing = 3u;
                    static constexpr uint8_t kStateDestroying = 4u;

                    uint8_t state{};
                    uint16_t space_id{};
                    uint32_t lookup_refs{};
                    uint64_t root_pa{};
                    uint64_t root_token{};
                    page_allocator_ops pages{};
                    smp_ops smp{};
                    ept_page_entry table_pages[kMaxEptPagesPerSpace]{};
                    size_t page_count{};
                    uint32_t attached_vcpus{};
                    uint32_t bound_vcpus{};
                    static constexpr uint32_t kExecEditBit = UINT32_C(1) << 31;
                    uint32_t exec_state{};
                    alignas(vmx::ept) uint8_t ept_storage[sizeof(vmx::ept)]{};
                    bool ept_constructed{};
                    bool external_backing{};
                    uint64_t active_view_token{};
                    ept_control external_ctrl{};
                    stage2_table_ops external_tables{};
                    stage2_control_ops external_ctrl_ops{};

                    vmx::ept &ept_obj() noexcept {
                        return *__builtin_launder(reinterpret_cast<vmx::ept *>(ept_storage));
                    }

                    const vmx::ept &ept_obj() const noexcept {
                        return *__builtin_launder(reinterpret_cast<const vmx::ept *>(ept_storage));
                    }
            };

            constinit spin_lock g_ept_table_lock{};
            constinit ept_space_slot g_ept_spaces[kMaxEptSpaces]{};

            ept_space_slot *find_active_ept_slot_by_root(uint64_t root_token) noexcept {
                const uint64_t masked = root_token & ~UINT64_C(0xfff);
                if (masked == 0u)
                    return nullptr;
                for (auto &slot : g_ept_spaces) {
                    if (__atomic_load_n(&slot.state, __ATOMIC_ACQUIRE) == ept_space_slot::kStateActive &&
                        (slot.ept_obj().eptp() & ~UINT64_C(0xfff)) == masked) {
                        return &slot;
                    }
                }
                return nullptr;
            }

            bool l2_ept_page_alloc(void *ctx, nested_sparse_page *page) noexcept {
                auto *cpu = static_cast<backend::cpu_state *>(ctx);
                if (!cpu || !page || !cpu->pages.alloc_page)
                    return false;
                uint64_t hpa = 0u;
                void *va = nullptr;
                if (!cpu->pages.alloc_page(cpu->pages.ctx, hpa, va) || !va || (hpa & 4095u) != 0u) {
                    if (hpa != 0u && cpu->pages.free_page)
                        cpu->pages.free_page(cpu->pages.ctx, hpa, va);
                    return false;
                }
                page->hpa = hpa;
                page->view = va;
                return true;
            }

            void l2_ept_page_free(void *ctx, nested_sparse_page page) noexcept {
                auto *cpu = static_cast<backend::cpu_state *>(ctx);
                if (!cpu || page.hpa == 0u)
                    return;
                if (cpu->pages.free_page)
                    cpu->pages.free_page(cpu->pages.ctx, page.hpa, page.view);
            }

            bool l2_ept_flush(void *ctx, uint64_t eptp) noexcept {
                auto *cpu = static_cast<backend::cpu_state *>(ctx);
                if (!cpu)
                    return true;
                if (cpu->pcpu_id >= 0) {
                    auto *slot = find_registered_pcpu(cpu->pcpu_id);
                    if (slot && slot->transport.session && slot->transport.session->owner.invept) {
                        return slot->transport.session->owner.invept(
                            slot->transport.session->owner.context, eptp);
                    }
                }
                if (cpu->smp.broadcast_invept)
                    return cpu->smp.broadcast_invept(cpu->smp.ctx, 0u, eptp);
                return true;
            }

            bool l2_ept02_destroy(backend::cpu_state &cpu) noexcept {
                bool ok = true;
                for (auto &s : g_l2_ept02) {
                    if (s.active && s.owner == &cpu) {
                        if (!nested_ept_sparse_destroy(&s.tree)) {
                            ok = false;
                        } else {
                            s = {};
                        }
                    }
                }
                return ok;
            }

            l2_ept02_slot *l2_ept02_find(backend::cpu_state &cpu) noexcept {
                if (cpu.pcpu_id >= 0 && static_cast<size_t>(cpu.pcpu_id) < backend::kMaxPcpus) {
                    auto &s = g_l2_ept02[static_cast<size_t>(cpu.pcpu_id)];
                    if (s.active && s.owner == &cpu)
                        return &s;
                }
                for (auto &s : g_l2_ept02) {
                    if (s.active && s.owner == &cpu)
                        return &s;
                }
                return nullptr;
            }

            bool l2_ept02_ensure(backend::cpu_state &cpu, uint64_t eptp12) noexcept {
                if (cpu.pcpu_id < 0 || static_cast<size_t>(cpu.pcpu_id) >= backend::kMaxPcpus)
                    return false;
                auto &s = g_l2_ept02[static_cast<size_t>(cpu.pcpu_id)];
                if (s.active && s.owner == &cpu && !s.tree.poisoned && s.eptp12 == eptp12)
                    return true;
                if (s.active) {
                    if (s.owner != &cpu)
                        return false;
                    if (!nested_ept_sparse_destroy(&s.tree))
                        return false;
                    s = {};
                }
                nested_sparse_ops ops{l2_ept_page_alloc, l2_ept_page_free, l2_ept_flush};
                if (!nested_ept_sparse_init(&s.tree, &ops, &cpu, 48u)) {
                    if (s.tree.root != nullptr) {
                        if (nested_ept_sparse_destroy(&s.tree)) {
                            s = {};
                        } else {
                            s.eptp12 = 0u;
                            s.active = true;
                            s.owner = &cpu;
                        }
                    }
                    return false;
                }
                s.eptp12 = eptp12;
                s.active = true;
                s.owner = &cpu;
                return true;
            }

            struct l0_ept_resolve_ctx {
                    ept_space_slot *slot{};
            };

            bool l0_ept_resolve(void *raw, uint64_t page_gpa, uint8_t, uint64_t *page_hpa,
                                const uint64_t **page_pointer, uint8_t *perm01) noexcept {
                auto *ctx = static_cast<l0_ept_resolve_ctx *>(raw);
                if (!ctx || !ctx->slot || (page_gpa & 4095u) != 0u)
                    return false;
                hv_ept_mapping m{};
                if (ctx->slot->ept_obj().translate(page_gpa, m) != HV_EPT_OK)
                    return false;
                const uint64_t hpa = m.hpa & ~UINT64_C(4095);
                if (page_hpa)
                    *page_hpa = hpa;
                if (perm01)
                    *perm01 = static_cast<uint8_t>(m.permissions) & 7u;
                if (page_pointer) {
                    if (!ctx->slot->external_tables.map)
                        return false;
                    *page_pointer = ctx->slot->external_tables.map(ctx->slot->external_tables.ctx, hpa);
                    if (!*page_pointer)
                        return false;
                }
                return true;
            }
            constinit uint64_t g_next_view_token = 1u;

            uint64_t alloc_view_token() noexcept {
                uint64_t cur = __atomic_load_n(&g_next_view_token, __ATOMIC_RELAXED);
                for (;;) {
                    if (cur == 0u)
                        return 0u;
                    const uint64_t next = (cur == UINT64_MAX) ? 0u : (cur + 1u);
                    if (__atomic_compare_exchange_n(&g_next_view_token, &cur, next, false, __ATOMIC_ACQ_REL,
                                                    __ATOMIC_RELAXED))
                        return cur;
                }
            }

            bool slot_view_valid(const void *raw, uint64_t token) noexcept {
                if (!raw || token == 0u)
                    return false;
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                return __atomic_load_n(&slot.state, __ATOMIC_ACQUIRE) == ept_space_slot::kStateActive &&
                       slot.ept_constructed && slot.external_backing &&
                       __atomic_load_n(&slot.active_view_token, __ATOMIC_ACQUIRE) == token;
            }

            uint32_t slot_running_vcpus(const ept_space_slot &slot) noexcept {
                return __atomic_load_n(&slot.exec_state, __ATOMIC_ACQUIRE) & ~ept_space_slot::kExecEditBit;
            }

            struct ept_edit_guard {
                    ept_space_slot *slot{};
                    bool acquired{};

                    explicit ept_edit_guard(ept_space_slot *in_slot) noexcept : slot(in_slot) {
                        if (!slot)
                            return;
                        uint32_t expected = 0u;
                        acquired = __atomic_compare_exchange_n(&slot->exec_state, &expected,
                                                               ept_space_slot::kExecEditBit, false, __ATOMIC_ACQ_REL,
                                                               __ATOMIC_ACQUIRE);
                    }

                    ~ept_edit_guard() noexcept {
                        if (acquired && slot)
                            __atomic_store_n(&slot->exec_state, 0u, __ATOMIC_RELEASE);
                    }

                    ept_edit_guard(const ept_edit_guard &) = delete;
                    ept_edit_guard &operator=(const ept_edit_guard &) = delete;
            };

            hv_status close_managed_ept_slot(ept_space_slot &slot) noexcept {
                {
                    spin_guard lk(g_ept_table_lock);
                    if (slot.state == ept_space_slot::kStateFree)
                        return hv_status::invalid_state;
                    if (slot.state != ept_space_slot::kStateActive)
                        return hv_status::busy;
                    if (!slot.ept_constructed || !slot.external_backing)
                        return hv_status::invalid_state;
                    if (slot.lookup_refs != 0u ||
                        __atomic_load_n(&slot.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                        __atomic_load_n(&slot.bound_vcpus, __ATOMIC_ACQUIRE) != 0u)
                        return hv_status::busy;
                    __atomic_store_n(&slot.state, ept_space_slot::kStateClosing, __ATOMIC_RELEASE);
                }
                auto restore_active = [&]() noexcept {
                    spin_guard lk(g_ept_table_lock);
                    __atomic_store_n(&slot.state, ept_space_slot::kStateActive, __ATOMIC_RELEASE);
                };
                ept_edit_guard guard(&slot);
                if (!guard.acquired) {
                    restore_active();
                    return hv_status::busy;
                }
                if (!slot.ept_obj().closed() && !slot.ept_obj().close()) {
                    restore_active();
                    return hv_status::hw_fault;
                }
                {
                    spin_guard lk(g_ept_table_lock);
                    slot.root_pa = 0u;
                    __atomic_store_n(&slot.root_token, UINT64_C(0), __ATOMIC_RELEASE);
                    slot.external_ctrl = {};
                    slot.external_tables = {};
                    slot.external_ctrl_ops = {};
                    __atomic_store_n(&slot.state, ept_space_slot::kStateActive, __ATOMIC_RELEASE);
                }
                return hv_status::ok;
            }

            constinit const hv_mmu_ops g_stage2_borrowed_mmu_ops{
                [](void *ctx, uint64_t gpa, uint64_t hpa, uint64_t sz, uint8_t perm, uint8_t mtype,
                   bool large) noexcept {
                    auto *slot = static_cast<ept_space_slot *>(ctx);
                    ept_edit_guard guard(slot);
                    if (!guard.acquired)
                        return hv_mmu_rc::inval;
                    return to_mmu_rc(slot->ept_obj().map(gpa, hpa, sz, perm, mtype, large));
                },
                [](void *ctx, uint64_t gpa, uint64_t sz) noexcept {
                    auto *slot = static_cast<ept_space_slot *>(ctx);
                    ept_edit_guard guard(slot);
                    if (!guard.acquired)
                        return hv_mmu_rc::inval;
                    return to_mmu_rc(slot->ept_obj().unmap(gpa, sz));
                },
                [](void *ctx, uint64_t gpa, uint64_t sz, uint8_t perm) noexcept {
                    auto *slot = static_cast<ept_space_slot *>(ctx);
                    ept_edit_guard guard(slot);
                    if (!guard.acquired)
                        return hv_mmu_rc::inval;
                    return to_mmu_rc(slot->ept_obj().protect(gpa, sz, perm));
                },
                [](void *ctx, uint64_t gpa, uint64_t sz, uint8_t mtype) noexcept {
                    auto *slot = static_cast<ept_space_slot *>(ctx);
                    ept_edit_guard guard(slot);
                    if (!guard.acquired)
                        return hv_mmu_rc::inval;
                    return to_mmu_rc(slot->ept_obj().retype(gpa, sz, mtype));
                },
                [](const void *ctx, uint64_t gpa, hv_mmu_map &out) noexcept {
                    hv_ept_mapping m{};
                    const auto r = static_cast<const ept_space_slot *>(ctx)->ept_obj().translate(gpa, m);
                    if (r == HV_EPT_OK)
                        out = {m.hpa, static_cast<uint8_t>(m.page_shift), static_cast<uint8_t>(m.permissions),
                               static_cast<uint8_t>(m.memory_type)};
                    return to_mmu_rc(r);
                },
                [](void *ctx) noexcept {
                    auto *slot = static_cast<ept_space_slot *>(ctx);
                    ept_edit_guard guard(slot);
                    return guard.acquired && slot->ept_obj().can_edit();
                },
                [](void *ctx) noexcept {
                    auto *slot = static_cast<ept_space_slot *>(ctx);
                    ept_edit_guard guard(slot);
                    return guard.acquired && slot->ept_obj().synchronize();
                },
                [](void *ctx) noexcept {
                    auto *slot = static_cast<ept_space_slot *>(ctx);
                    ept_edit_guard guard(slot);
                    return guard.acquired && slot->ept_obj().publish();
                },
                [](void *ctx) noexcept {
                    auto *slot = static_cast<ept_space_slot *>(ctx);
                    return close_managed_ept_slot(*slot) == hv_status::ok;
                },
                [](const void *ctx) noexcept { return static_cast<const ept_space_slot *>(ctx)->ept_obj().ready(); },
                [](const void *ctx) noexcept { return static_cast<const ept_space_slot *>(ctx)->ept_obj().failed(); },
                [](const void *ctx) noexcept { return static_cast<const ept_space_slot *>(ctx)->ept_obj().closed(); },
                [](const void *ctx) noexcept {
                    return static_cast<const ept_space_slot *>(ctx)->ept_obj().eptp() & ~UINT64_C(0xfff);
                },
            };

            struct ept_slot_ref {
                    ept_space_slot *slot{};

                    ept_slot_ref() noexcept = default;
                    explicit ept_slot_ref(ept_space_slot *in_slot) noexcept : slot(in_slot) {}
                    ~ept_slot_ref() noexcept { release(); }

                    void release() noexcept {
                        if (!slot)
                            return;
                        spin_guard lk(g_ept_table_lock);
                        if (slot->lookup_refs > 0u)
                            --slot->lookup_refs;
                        slot = nullptr;
                    }

                    ept_space_slot *get() const noexcept { return slot; }
                    explicit operator bool() const noexcept { return slot != nullptr; }
                    ept_slot_ref(const ept_slot_ref &) = delete;
                    ept_slot_ref &operator=(const ept_slot_ref &) = delete;
            };

            ept_slot_ref acquire_ept_slot_by_root(uint64_t root_pa) noexcept {
                if (root_pa == 0)
                    return {};
                spin_guard lk(g_ept_table_lock);
                for (size_t i = 0; i < kMaxEptSpaces; ++i) {
                    auto &s = g_ept_spaces[i];
                    if (s.state == ept_space_slot::kStateActive && s.ept_constructed && s.root_pa == root_pa) {
                        ++s.lookup_refs;
                        return ept_slot_ref(&s);
                    }
                }
                return {};
            }

            ept_slot_ref acquire_ept_slot_by_token(uint16_t space_id, uint64_t root_token) noexcept {
                if (root_token == 0)
                    return {};
                spin_guard lk(g_ept_table_lock);
                for (size_t i = 0; i < kMaxEptSpaces; ++i) {
                    auto &s = g_ept_spaces[i];
                    if (s.state == ept_space_slot::kStateActive && s.ept_constructed && s.space_id == space_id &&
                        s.root_token == root_token) {
                        ++s.lookup_refs;
                        return ept_slot_ref(&s);
                    }
                }
                return {};
            }

            ept_slot_ref acquire_managed_ept_slot(uint32_t slot_idx) noexcept {
                if (slot_idx >= kMaxEptSpaces)
                    return {};
                spin_guard lk(g_ept_table_lock);
                auto &s = g_ept_spaces[slot_idx];
                if (s.state == ept_space_slot::kStateActive && s.ept_constructed && s.external_backing) {
                    ++s.lookup_refs;
                    return ept_slot_ref(&s);
                }
                return {};
            }

            ept_space_slot *tracked_ept_slot(const backend::cpu_state &cpu) noexcept {
                if (!cpu.ept_tracked || cpu.ept_slot_idx < 0 ||
                    static_cast<size_t>(cpu.ept_slot_idx) >= kMaxEptSpaces)
                    return nullptr;
                auto &slot = g_ept_spaces[static_cast<size_t>(cpu.ept_slot_idx)];
                const uint8_t st = __atomic_load_n(&slot.state, __ATOMIC_ACQUIRE);
                if (st == ept_space_slot::kStateFree || st == ept_space_slot::kStateClaiming ||
                    !slot.ept_constructed ||
                    __atomic_load_n(&slot.root_token, __ATOMIC_ACQUIRE) != cpu.eptp)
                    return nullptr;
                return &slot;
            }

            uint64_t slot_allocate_page(void *raw, unsigned, uint64_t) noexcept {
                auto &slot = *static_cast<ept_space_slot *>(raw);
                if (!slot.pages.alloc_page || slot.page_count >= kMaxEptPagesPerSpace)
                    return 0;
                uint64_t hpa = 0;
                void *va = nullptr;
                if (!slot.pages.alloc_page(slot.pages.ctx, hpa, va))
                    return 0;
                if (hpa == 0 || (hpa & 0xfffu) != 0 || !va || (reinterpret_cast<uintptr_t>(va) & 0xfffu) != 0)
                    return 0;
                for (size_t i = 0; i < slot.page_count; ++i) {
                    if (slot.table_pages[i].live && slot.table_pages[i].hpa == hpa)
                        return 0;
                }
                auto *words = static_cast<uint64_t *>(va);
                for (size_t i = 0; i < 512; ++i)
                    words[i] = 0;
                slot.table_pages[slot.page_count++] = {hpa, va, true};
                return hpa;
            }

            uint64_t *slot_map_page(void *raw, uint64_t pa) noexcept {
                auto &slot = *static_cast<ept_space_slot *>(raw);
                for (size_t i = 0; i < slot.page_count; ++i) {
                    if (slot.table_pages[i].live && slot.table_pages[i].hpa == pa)
                        return static_cast<uint64_t *>(slot.table_pages[i].va);
                }
                return nullptr;
            }

            bool slot_owns_page(void *raw, uint64_t pa) noexcept {
                return slot_map_page(raw, pa) != nullptr;
            }

            bool slot_quiescent(void *raw) noexcept {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                return slot_running_vcpus(slot) == 0u;
            }

            bool slot_detached(void *raw) noexcept {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                return __atomic_load_n(&slot.bound_vcpus, __ATOMIC_ACQUIRE) == 0u &&
                       __atomic_load_n(&slot.attached_vcpus, __ATOMIC_ACQUIRE) == 0u &&
                       slot_running_vcpus(slot) == 0u;
            }

            bool slot_invalidate(void *raw, uint64_t eptp) noexcept {
                auto &slot = *static_cast<ept_space_slot *>(raw);
                if (!slot.smp.broadcast_invept)
                    return false;
                return slot.smp.broadcast_invept(slot.smp.ctx, slot.space_id, eptp);
            }

            bool slot_release_tables(void *raw) noexcept {
                auto &slot = *static_cast<ept_space_slot *>(raw);
                if (!slot.pages.free_page)
                    return false;
                for (size_t i = 0; i < slot.page_count; ++i) {
                    if (slot.table_pages[i].live) {
                        slot.pages.free_page(slot.pages.ctx, slot.table_pages[i].hpa, slot.table_pages[i].va);
                        slot.table_pages[i].live = false;
                    }
                }
                slot.page_count = 0;
                return true;
            }

            uint64_t slot_external_alloc(void *raw, unsigned level, uint64_t hint) {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                return slot.external_tables.allocate
                           ? slot.external_tables.allocate(slot.external_tables.ctx, level, hint)
                           : 0u;
            }

            uint64_t *slot_external_map(void *raw, uint64_t pa) {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                return slot.external_tables.map ? slot.external_tables.map(slot.external_tables.ctx, pa) : nullptr;
            }

            bool slot_external_owns(void *raw, uint64_t pa) {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                return slot.external_tables.owns ? slot.external_tables.owns(slot.external_tables.ctx, pa) : false;
            }

            bool slot_external_ops_quiescent(void *raw) {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                if (slot_running_vcpus(slot) != 0u || !slot.external_ctrl_ops.quiescent)
                    return false;
                return slot.external_ctrl_ops.quiescent(slot.external_ctrl_ops.ctx);
            }

            bool slot_external_ops_detached(void *raw) {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                if (__atomic_load_n(&slot.bound_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                    __atomic_load_n(&slot.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                    slot_running_vcpus(slot) != 0u || !slot.external_ctrl_ops.detached)
                    return false;
                return slot.external_ctrl_ops.detached(slot.external_ctrl_ops.ctx);
            }

            bool slot_external_ops_invalidate(void *raw, uint64_t eptp) {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                if (!slot.external_ctrl_ops.invalidate)
                    return false;
                return slot.external_ctrl_ops.invalidate(slot.external_ctrl_ops.ctx, eptp);
            }

            bool slot_external_ops_release_tables(void *raw) {
                auto &slot = *static_cast<ept_space_slot *>(raw);
                if (__atomic_load_n(&slot.bound_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                    __atomic_load_n(&slot.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                    slot_running_vcpus(slot) != 0u ||
                    !slot.external_ctrl_ops.release_tables)
                    return false;
                return slot.external_ctrl_ops.release_tables(slot.external_ctrl_ops.ctx);
            }

            bool slot_external_quiescent(void *raw) noexcept {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                if (slot_running_vcpus(slot) != 0u || !slot.external_ctrl.quiescent)
                    return false;
                return slot.external_ctrl.quiescent(slot.external_ctrl.context);
            }

            bool slot_external_detached(void *raw) noexcept {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                if (__atomic_load_n(&slot.bound_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                    __atomic_load_n(&slot.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                    slot_running_vcpus(slot) != 0u || !slot.external_ctrl.detached)
                    return false;
                return slot.external_ctrl.detached(slot.external_ctrl.context);
            }

            bool slot_external_invalidate(void *raw, uint64_t eptp) noexcept {
                const auto &slot = *static_cast<const ept_space_slot *>(raw);
                if (!slot.external_ctrl.invalidate)
                    return false;
                return slot.external_ctrl.invalidate(slot.external_ctrl.context, eptp);
            }

            bool slot_external_release_tables(void *raw) noexcept {
                auto &slot = *static_cast<ept_space_slot *>(raw);
                if (__atomic_load_n(&slot.bound_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                    __atomic_load_n(&slot.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                    slot_running_vcpus(slot) != 0u || !slot.external_ctrl.release_tables)
                    return false;
                return slot.external_ctrl.release_tables(slot.external_ctrl.context);
            }

            bool to_ept_mtype(mem_cache_type cache, unsigned &out) noexcept {
                switch (cache) {
                    case mem_cache_type::wb: out = 6u; return true;
                    case mem_cache_type::uc: out = 0u; return true;
                    case mem_cache_type::wc: out = 1u; return true;
                    case mem_cache_type::wt: out = 4u; return true;
                    default: return false;
                }
            }

            hv_status to_hv_status(hv_ept_result r) noexcept {
                switch (r) {
                    case HV_EPT_OK: return hv_status::ok;
                    case HV_EPT_INVALID: return hv_status::invalid_arg;
                    case HV_EPT_CONFLICT: return hv_status::busy;
                    case HV_EPT_ABSENT: return hv_status::invalid_arg;
                    case HV_EPT_RESOURCE: return hv_status::no_memory;
                    default: return hv_status::hw_fault;
                }
            }
        }  // namespace

        hv_status backend::register_pcpu(uint32_t pcpu_id, const pcpu_transport &transport) noexcept {
            if (pcpu_id >= kMaxPcpus || !transport.session || !transport.ops)
                return hv_status::invalid_arg;
            spin_guard lk(g_pcpu_table_lock);
            auto &slot = g_pcpus[pcpu_id];
            if (slot.state != pcpu_slot::kStateFree || slot.ctrl_busy != 0u)
                return hv_status::busy;
            slot.transport = transport;
            slot.permanent_quarantine = false;
            __atomic_store_n(&slot.active_vcpus, 0u, __ATOMIC_RELAXED);
            __atomic_store_n(&slot.uncleared_vmcs, 0u, __ATOMIC_RELAXED);
            __atomic_store_n(&slot.owned_vmcs, 0u, __ATOMIC_RELAXED);
            __atomic_store_n(&slot.state, pcpu_slot::kStateRegistered, __ATOMIC_RELEASE);
            return hv_status::ok;
        }

        hv_status backend::unregister_pcpu(uint32_t pcpu_id) noexcept {
            if (pcpu_id >= kMaxPcpus)
                return hv_status::invalid_arg;
            spin_guard lk(g_pcpu_table_lock);
            auto &slot = g_pcpus[pcpu_id];
            if (slot.state == pcpu_slot::kStateFree)
                return hv_status::ok;
            const auto *sess = slot.transport.session;
            if (slot.ctrl_busy != 0u || __atomic_load_n(&slot.active_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                __atomic_load_n(&slot.uncleared_vmcs, __ATOMIC_ACQUIRE) != 0u ||
                __atomic_load_n(&slot.owned_vmcs, __ATOMIC_ACQUIRE) != 0u ||
                (sess && (sess->cpu.active || sess->cpu.page != 0 || sess->vmcs.page != 0)))
                return hv_status::busy;
            slot = {};
            __atomic_store_n(&slot.state, pcpu_slot::kStateFree, __ATOMIC_RELEASE);
            return hv_status::ok;
        }

        hv_status backend::set_pcpu_runner(uint32_t pcpu_id, void *run_ctx,
                                           bool (*vmread)(void *ctx, uint32_t field, uint64_t *out) noexcept,
                                           bool (*enter)(void *ctx) noexcept) noexcept {
            if (pcpu_id >= kMaxPcpus)
                return hv_status::invalid_arg;
            spin_guard lk(g_pcpu_table_lock);
            auto &slot = g_pcpus[pcpu_id];
            if (slot.state != pcpu_slot::kStateRegistered || !slot.transport.session)
                return hv_status::unsupported;
            slot.transport.run_ctx = run_ctx;
            if (vmread)
                slot.transport.vmread = vmread;
            slot.transport.enter = enter;
            return hv_status::ok;
        }

        hv_status backend::probe(hv_caps &caps) noexcept {
            return probe_caps(caps);
        }

        hv_status backend::enable_pcpu(uint32_t pcpu_id) noexcept {
            if (pcpu_id >= kMaxPcpus)
                return hv_status::invalid_arg;
            auto &slot = g_pcpus[pcpu_id];
            lvh_context *sess_ptr = nullptr;
            const lvh_ops *ops_ptr = nullptr;
            {
                spin_guard lk(g_pcpu_table_lock);
                if (slot.state != pcpu_slot::kStateRegistered || !slot.transport.session || !slot.transport.ops)
                    return hv_status::unsupported;
                if (slot.ctrl_busy != 0u)
                    return hv_status::busy;
                sess_ptr = slot.transport.session;
                ops_ptr = slot.transport.ops;
                if (sess_ptr->quarantined)
                    return hv_status::invalid_state;
                if (sess_ptr->cpu.active)
                    return hv_status::busy;
                slot.ctrl_busy = 1u;
            }
            struct ctrl_busy_guard {
                pcpu_slot &s;
                ~ctrl_busy_guard() noexcept {
                    spin_guard lk(g_pcpu_table_lock);
                    s.ctrl_busy = 0u;
                }
            } busy_guard{slot};
            if (!vmx_session(*sess_ptr).open_cpu(ops_ptr))
                return sess_ptr->quarantined ? hv_status::invalid_state : hv_status::hw_fault;
            return hv_status::ok;
        }

        hv_status backend::disable_pcpu(uint32_t pcpu_id) noexcept {
            if (pcpu_id >= kMaxPcpus)
                return hv_status::invalid_arg;
            auto &slot = g_pcpus[pcpu_id];
            lvh_context *sess_ptr = nullptr;
            {
                spin_guard lk(g_pcpu_table_lock);
                if (slot.state != pcpu_slot::kStateRegistered || !slot.transport.session)
                    return hv_status::unsupported;
                if (slot.ctrl_busy != 0u || __atomic_load_n(&slot.active_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                    __atomic_load_n(&slot.uncleared_vmcs, __ATOMIC_ACQUIRE) != 0u)
                    return hv_status::busy;
                sess_ptr = slot.transport.session;
                if (sess_ptr->quarantined)
                    return hv_status::invalid_state;
                slot.ctrl_busy = 1u;
            }
            struct ctrl_busy_guard {
                pcpu_slot &s;
                ~ctrl_busy_guard() noexcept {
                    spin_guard lk(g_pcpu_table_lock);
                    s.ctrl_busy = 0u;
                }
            } busy_guard{slot};
            if (!vmx_session(*sess_ptr).close())
                return hv_status::hw_fault;
            return hv_status::ok;
        }

        hv_status backend::open_pcpu(uint32_t pcpu_id, const pcpu_transport &transport) noexcept {
            const auto reg = register_pcpu(pcpu_id, transport);
            if (reg != hv_status::ok)
                return reg;
            const auto en = enable_pcpu(pcpu_id);
            if (en != hv_status::ok) {
                (void)unregister_pcpu(pcpu_id);
                return en;
            }
            return hv_status::ok;
        }

        hv_status backend::close_pcpu(uint32_t pcpu_id) noexcept {
            const auto dis = disable_pcpu(pcpu_id);
            if (dis != hv_status::ok)
                return dis;
            return unregister_pcpu(pcpu_id);
        }

        hv_status backend::mmu_init(const host_ops &ops, const hv_caps &caps, uint16_t space_id, uint64_t &root_pa,
                                    uint64_t &root_token) noexcept {
            root_pa = 0;
            root_token = 0;
            if (!ops.pages.alloc_page || !ops.pages.free_page || !ops.smp.broadcast_invept)
                return hv_status::invalid_arg;
            const unsigned phys_bits = caps.phys_addr_bits ? static_cast<unsigned>(caps.phys_addr_bits) : 48u;
            if (phys_bits < 32u || phys_bits > 52u)
                return hv_status::invalid_arg;

            ept_space_slot *slot = nullptr;
            {
                spin_guard lk(g_ept_table_lock);
                for (size_t i = 0; i < kMaxEptSpaces; ++i) {
                    if (g_ept_spaces[i].state == ept_space_slot::kStateFree && g_ept_spaces[i].lookup_refs == 0u) {
                        slot = &g_ept_spaces[i];
                        *slot = {};
                        __atomic_store_n(&slot->state, ept_space_slot::kStateClaiming, __ATOMIC_RELEASE);
                        break;
                    }
                }
            }
            if (!slot)
                return hv_status::no_memory;

            slot->space_id = space_id;
            slot->pages = ops.pages;
            slot->smp = ops.smp;
            new (slot->ept_storage, detail::placement_tag{}) vmx::ept();

            const ept_caps ec{phys_bits, true, true, true, true};
            const hv_ept_pages pages{slot, slot_allocate_page, slot_map_page, slot_owns_page};
            const ept_control ctrl{slot, slot_quiescent, slot_invalidate, slot_detached, slot_release_tables};

            if (!slot->ept_obj().initialize(ec, pages, ctrl)) {
                (void)slot->ept_obj().close();
                slot->ept_obj().~ept();
                spin_guard lk(g_ept_table_lock);
                *slot = {};
                __atomic_store_n(&slot->state, ept_space_slot::kStateFree, __ATOMIC_RELEASE);
                return hv_status::no_memory;
            }
            if (!slot->ept_obj().publish()) {
                (void)slot->ept_obj().close();
                slot->ept_obj().~ept();
                spin_guard lk(g_ept_table_lock);
                *slot = {};
                __atomic_store_n(&slot->state, ept_space_slot::kStateFree, __ATOMIC_RELEASE);
                return hv_status::hw_fault;
            }

            const uint64_t tok = slot->ept_obj().eptp();
            const uint64_t pa = tok & ~UINT64_C(0xfff);
            {
                spin_guard lk(g_ept_table_lock);
                slot->ept_constructed = true;
                __atomic_store_n(&slot->root_token, tok, __ATOMIC_RELEASE);
                slot->root_pa = pa;
                __atomic_store_n(&slot->state, ept_space_slot::kStateActive, __ATOMIC_RELEASE);
            }
            root_pa = pa;
            root_token = tok;
            return hv_status::ok;
        }

        hv_status backend::mmu_destroy(uint64_t root_pa) noexcept {
            if (root_pa == 0)
                return hv_status::invalid_arg;
            ept_space_slot *slot = nullptr;
            {
                spin_guard lk(g_ept_table_lock);
                for (size_t i = 0; i < kMaxEptSpaces; ++i) {
                    auto &s = g_ept_spaces[i];
                    if (s.state == ept_space_slot::kStateActive && s.ept_constructed && s.root_pa == root_pa) {
                        if (s.external_backing)
                            return hv_status::invalid_state;
                        if (s.lookup_refs != 0u)
                            return hv_status::busy;
                        if (__atomic_load_n(&s.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                            __atomic_load_n(&s.bound_vcpus, __ATOMIC_ACQUIRE) != 0u || slot_running_vcpus(s) != 0u)
                            return hv_status::hw_fault;
                        __atomic_store_n(&s.state, ept_space_slot::kStateDestroying, __ATOMIC_RELEASE);
                        slot = &s;
                        break;
                    }
                }
            }
            if (!slot)
                return hv_status::invalid_arg;
            auto restore_active = [&]() noexcept {
                spin_guard lk(g_ept_table_lock);
                __atomic_store_n(&slot->state, ept_space_slot::kStateActive, __ATOMIC_RELEASE);
            };
            ept_edit_guard guard(slot);
            if (!guard.acquired) {
                restore_active();
                return hv_status::busy;
            }
            if (!slot->ept_obj().close()) {
                restore_active();
                return hv_status::hw_fault;
            }
            slot->ept_obj().~ept();
            guard.slot = nullptr;
            spin_guard lk(g_ept_table_lock);
            *slot = {};
            __atomic_store_n(&slot->state, ept_space_slot::kStateFree, __ATOMIC_RELEASE);
            return hv_status::ok;
        }

        hv_status backend::mmu_map(uint64_t root_pa, uint64_t gpa, uint64_t hpa, uint64_t size, mem_perm perm) noexcept {
            if (root_pa == 0 || size == 0 || (gpa & 0xfffu) || (hpa & 0xfffu) || (size & 0xfffu) ||
                gpa + size < gpa || hpa + size < hpa)
                return hv_status::invalid_arg;
            const unsigned perms = (perm.r ? 1u : 0u) | (perm.w ? 2u : 0u) | (perm.x ? 4u : 0u);
            unsigned mtype = 0;
            if (!(perms & 1u) || !to_ept_mtype(perm.cache, mtype))
                return hv_status::invalid_arg;
            auto ref = acquire_ept_slot_by_root(root_pa);
            if (!ref)
                return hv_status::invalid_arg;
            auto *slot = ref.get();
            ept_edit_guard guard(slot);
            if (!guard.acquired)
                return hv_status::busy;
            if (slot->ept_obj().failed())
                return hv_status::invalid_state;
            return to_hv_status(slot->ept_obj().map(gpa, hpa, size, perms, mtype, true));
        }

        hv_status backend::mmu_unmap(uint64_t root_pa, uint64_t gpa, uint64_t size) noexcept {
            if (root_pa == 0 || size == 0 || (gpa & 0xfffu) || (size & 0xfffu) || gpa + size < gpa)
                return hv_status::invalid_arg;
            auto ref = acquire_ept_slot_by_root(root_pa);
            if (!ref)
                return hv_status::invalid_arg;
            auto *slot = ref.get();
            ept_edit_guard guard(slot);
            if (!guard.acquired)
                return hv_status::busy;
            if (slot->ept_obj().failed())
                return hv_status::invalid_state;
            return to_hv_status(slot->ept_obj().unmap(gpa, size));
        }

        hv_status backend::mmu_protect(uint64_t root_pa, uint64_t gpa, uint64_t size, mem_perm perm) noexcept {
            if (root_pa == 0 || size == 0 || (gpa & 0xfffu) || (size & 0xfffu) || gpa + size < gpa)
                return hv_status::invalid_arg;
            const unsigned perms = (perm.r ? 1u : 0u) | (perm.w ? 2u : 0u) | (perm.x ? 4u : 0u);
            if (!(perms & 1u))
                return hv_status::invalid_arg;
            auto ref = acquire_ept_slot_by_root(root_pa);
            if (!ref)
                return hv_status::invalid_arg;
            auto *slot = ref.get();
            ept_edit_guard guard(slot);
            if (!guard.acquired)
                return hv_status::busy;
            if (slot->ept_obj().failed())
                return hv_status::invalid_state;
            return to_hv_status(slot->ept_obj().protect(gpa, size, perms));
        }

        hv_status backend::mmu_flush(uint16_t space_id, uint64_t root_token) noexcept {
            auto ref = acquire_ept_slot_by_token(space_id, root_token);
            if (!ref)
                return hv_status::invalid_arg;
            auto *slot = ref.get();
            ept_edit_guard guard(slot);
            if (!guard.acquired)
                return hv_status::busy;
            if (slot->ept_obj().failed())
                return hv_status::invalid_state;
            return slot->ept_obj().synchronize() ? hv_status::ok : hv_status::hw_fault;
        }

        hv_status backend::mmu_managed_acquire(uint32_t &out_slot) noexcept {
            out_slot = UINT32_MAX;
            ept_space_slot *slot = nullptr;
            uint32_t idx = UINT32_MAX;
            {
                spin_guard lk(g_ept_table_lock);
                for (size_t i = 0; i < kMaxEptSpaces; ++i) {
                    if (g_ept_spaces[i].state == ept_space_slot::kStateFree && g_ept_spaces[i].lookup_refs == 0u) {
                        slot = &g_ept_spaces[i];
                        *slot = {};
                        __atomic_store_n(&slot->state, ept_space_slot::kStateClaiming, __ATOMIC_RELEASE);
                        idx = static_cast<uint32_t>(i);
                        break;
                    }
                }
            }
            if (!slot)
                return hv_status::no_memory;
            new (slot->ept_storage, detail::placement_tag{}) vmx::ept();
            {
                spin_guard lk(g_ept_table_lock);
                slot->ept_constructed = true;
                slot->external_backing = true;
                __atomic_store_n(&slot->active_view_token, UINT64_C(0), __ATOMIC_RELEASE);
                __atomic_store_n(&slot->state, ept_space_slot::kStateActive, __ATOMIC_RELEASE);
            }
            out_slot = idx;
            return hv_status::ok;
        }

        hv_status backend::mmu_managed_init(uint32_t slot_idx, unsigned phys_addr_bits,
                                            const stage2_table_ops &tables, const stage2_control_ops &ctrl,
                                            uint64_t &out_root_pa, uint64_t &out_root_token) noexcept {
            out_root_pa = 0;
            out_root_token = 0;
            auto ref = acquire_managed_ept_slot(slot_idx);
            if (!ref)
                return hv_status::invalid_state;
            auto &s = *ref.get();
            ept_edit_guard guard(&s);
            if (!guard.acquired || !s.ept_obj().closed() ||
                __atomic_load_n(&s.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                __atomic_load_n(&s.bound_vcpus, __ATOMIC_ACQUIRE) != 0u)
                return hv_status::busy;
            if (phys_addr_bits < 32u || phys_addr_bits > 52u || !tables.allocate || !tables.map || !tables.owns ||
                !ctrl.quiescent || !ctrl.invalidate || !ctrl.detached || !ctrl.release_tables)
                return hv_status::invalid_arg;
            const stage2_table_ops prev_tables = s.external_tables;
            const stage2_control_ops prev_ctrl = s.external_ctrl_ops;
            s.external_tables = tables;
            s.external_ctrl_ops = ctrl;
            const ept_caps caps{phys_addr_bits, true, true, true, true};
            const hv_ept_pages wrapped_pages{&s, slot_external_alloc, slot_external_map, slot_external_owns};
            const ept_control wrapped_ctrl{&s, slot_external_ops_quiescent, slot_external_ops_invalidate,
                                           slot_external_ops_detached, slot_external_ops_release_tables};
            if (!s.ept_obj().initialize(caps, wrapped_pages, wrapped_ctrl)) {
                if (s.ept_obj().closed()) {
                    s.external_tables = prev_tables;
                    s.external_ctrl_ops = prev_ctrl;
                }
                return hv_status::hw_fault;
            }
            const uint64_t tok = s.ept_obj().eptp();
            const uint64_t pa = tok & ~UINT64_C(0xfff);
            {
                spin_guard lk(g_ept_table_lock);
                __atomic_store_n(&s.root_token, tok, __ATOMIC_RELEASE);
                s.root_pa = pa;
            }
            out_root_pa = pa;
            out_root_token = tok;
            return hv_status::ok;
        }

        hv_status backend::mmu_managed_borrow(uint32_t slot_idx, hv_mmu &out) noexcept {
            out = {};
            if (slot_idx >= kMaxEptSpaces)
                return hv_status::invalid_state;
            spin_guard lk(g_ept_table_lock);
            auto &s = g_ept_spaces[slot_idx];
            if (s.state != ept_space_slot::kStateActive || !s.ept_constructed || !s.external_backing)
                return hv_status::invalid_state;
            if (__atomic_load_n(&s.active_view_token, __ATOMIC_ACQUIRE) != 0u)
                return hv_status::busy;
            const uint64_t token = alloc_view_token();
            if (token == 0u)
                return hv_status::invalid_state;
            __atomic_store_n(&s.active_view_token, token, __ATOMIC_RELEASE);
            out = hv_mmu(&s, &g_stage2_borrowed_mmu_ops, &slot_view_valid, token);
            return hv_status::ok;
        }

        void backend::mmu_managed_revoke(uint32_t slot_idx) noexcept {
            if (slot_idx >= kMaxEptSpaces)
                return;
            spin_guard lk(g_ept_table_lock);
            auto &s = g_ept_spaces[slot_idx];
            if (s.state != ept_space_slot::kStateFree && s.state != ept_space_slot::kStateClaiming &&
                s.external_backing)
                __atomic_store_n(&s.active_view_token, UINT64_C(0), __ATOMIC_RELEASE);
        }

        bool backend::mmu_managed_can_edit(uint32_t slot_idx) noexcept {
            auto ref = acquire_managed_ept_slot(slot_idx);
            if (!ref)
                return false;
            auto &s = *ref.get();
            ept_edit_guard guard(&s);
            return guard.acquired && s.ept_obj().can_edit();
        }

        hv_mmu_rc backend::mmu_managed_translate(uint32_t slot_idx, uint64_t gpa, hv_mmu_map &out) noexcept {
            auto ref = acquire_managed_ept_slot(slot_idx);
            if (!ref)
                return hv_mmu_rc::inval;
            const auto &s = *ref.get();
            hv_ept_mapping m{};
            const auto r = s.ept_obj().translate(gpa, m);
            if (r == HV_EPT_OK)
                out = {m.hpa, static_cast<uint8_t>(m.page_shift), static_cast<uint8_t>(m.permissions),
                       static_cast<uint8_t>(m.memory_type)};
            return to_mmu_rc(r);
        }

        uint64_t backend::mmu_managed_root_token(uint32_t slot_idx) noexcept {
            auto ref = acquire_managed_ept_slot(slot_idx);
            if (!ref)
                return 0u;
            const auto &s = *ref.get();
            if (s.ept_obj().closed())
                return 0u;
            return __atomic_load_n(&s.root_token, __ATOMIC_ACQUIRE);
        }

        bool backend::mmu_managed_accepts_vcpu(uint32_t slot_idx) noexcept {
            auto ref = acquire_managed_ept_slot(slot_idx);
            if (!ref)
                return false;
            const auto &s = *ref.get();
            if (__atomic_load_n(&s.root_token, __ATOMIC_ACQUIRE) == 0u)
                return false;
            const auto &ept = s.ept_obj();
            return !ept.closed() && !ept.closing() && !ept.failed();
        }

        hv_status backend::mmu_managed_close(uint32_t slot_idx) noexcept {
            if (slot_idx >= kMaxEptSpaces)
                return hv_status::invalid_state;
            return close_managed_ept_slot(g_ept_spaces[slot_idx]);
        }

        hv_status backend::mmu_managed_release(uint32_t slot_idx) noexcept {
            if (slot_idx >= kMaxEptSpaces)
                return hv_status::invalid_state;
            ept_space_slot *slot = nullptr;
            {
                spin_guard lk(g_ept_table_lock);
                auto &s = g_ept_spaces[slot_idx];
                if (s.state == ept_space_slot::kStateFree)
                    return hv_status::ok;
                if (s.state != ept_space_slot::kStateActive)
                    return hv_status::busy;
                if (!s.external_backing)
                    return hv_status::invalid_state;
                if (s.lookup_refs != 0u || __atomic_load_n(&s.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                    __atomic_load_n(&s.bound_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                    __atomic_load_n(&s.exec_state, __ATOMIC_ACQUIRE) != 0u ||
                    __atomic_load_n(&s.active_view_token, __ATOMIC_ACQUIRE) != 0u || !s.ept_obj().closed())
                    return hv_status::busy;
                __atomic_store_n(&s.state, ept_space_slot::kStateDestroying, __ATOMIC_RELEASE);
                slot = &s;
            }
            slot->ept_obj().~ept();
            spin_guard lk(g_ept_table_lock);
            *slot = {};
            __atomic_store_n(&slot->state, ept_space_slot::kStateFree, __ATOMIC_RELEASE);
            return hv_status::ok;
        }

        backend::stage2_space::~stage2_space() noexcept {
            if (_slot != kInvalidSlot)
                __builtin_trap();
        }

        hv_status backend::stage2_space::acquire() noexcept {
            if (_slot != kInvalidSlot)
                return hv_status::busy;
            return mmu_managed_acquire(_slot);
        }

        hv_status backend::stage2_space::borrow_mmu(hv_mmu &out) noexcept {
            return mmu_managed_borrow(_slot, out);
        }

        void backend::stage2_space::revoke_mmu() noexcept {
            mmu_managed_revoke(_slot);
        }

        hv_status backend::stage2_space::init(const ept_caps &caps, const hv_ept_pages &pages,
                                              const ept_control &ctrl, uint64_t &out_eptp) noexcept {
            out_eptp = 0;
            auto ref = acquire_managed_ept_slot(_slot);
            if (!ref)
                return hv_status::invalid_state;
            auto &s = *ref.get();
            ept_edit_guard guard(&s);
            if (!guard.acquired || !s.ept_obj().closed() ||
                __atomic_load_n(&s.attached_vcpus, __ATOMIC_ACQUIRE) != 0u ||
                __atomic_load_n(&s.bound_vcpus, __ATOMIC_ACQUIRE) != 0u)
                return hv_status::busy;
            if (!pages.allocate || !pages.map || !pages.owns || !ctrl.quiescent || !ctrl.invalidate ||
                !ctrl.detached || !ctrl.release_tables)
                return hv_status::invalid_arg;
            const ept_control prev_ctrl = s.external_ctrl;
            s.external_ctrl = ctrl;
            const ept_control wrapped{&s, slot_external_quiescent, slot_external_invalidate, slot_external_detached,
                                      slot_external_release_tables};
            if (!s.ept_obj().initialize(caps, pages, wrapped)) {
                if (s.ept_obj().closed())
                    s.external_ctrl = prev_ctrl;
                return hv_status::hw_fault;
            }
            const uint64_t tok = s.ept_obj().eptp();
            const uint64_t pa = tok & ~UINT64_C(0xfff);
            {
                spin_guard lk(g_ept_table_lock);
                __atomic_store_n(&s.root_token, tok, __ATOMIC_RELEASE);
                s.root_pa = pa;
            }
            out_eptp = tok;
            return hv_status::ok;
        }

        bool backend::stage2_space::can_edit() const noexcept {
            return mmu_managed_can_edit(_slot);
        }

        hv_mmu_rc backend::stage2_space::translate(uint64_t gpa, hv_mmu_map &out) const noexcept {
            return mmu_managed_translate(_slot, gpa, out);
        }

        hv_status backend::stage2_space::close() noexcept {
            return mmu_managed_close(_slot);
        }

        hv_status backend::stage2_space::release() noexcept {
            if (_slot == kInvalidSlot)
                return hv_status::ok;
            const auto st = mmu_managed_release(_slot);
            if (st == hv_status::ok)
                _slot = kInvalidSlot;
            return st;
        }

        namespace {

            hv_status run_on_pcpu(backend::cpu_state &cpu, uint32_t target_pcpu, bool (*fn)(void *) noexcept,
                                  void *fn_ctx) noexcept {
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

            bool check_unconfirmed_retired(backend::cpu_state &cpu) noexcept {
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

            uint64_t effective_pcpu_xstate_cap(const pcpu_slot &slot) noexcept {
                return slot.transport.xstate_cap_mask
                           ? slot.transport.xstate_cap_mask
                           : (kHvXstateCapXcr0 | kHvXstateCapFxsave);
            }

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

            bool release_vmcs_page(backend::cpu_state &cpu, lvh_context *owner_sess) noexcept {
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

            bool release_msr_swap_page(backend::cpu_state &cpu, lvh_context *owner_sess) noexcept {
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

            void populate_msr_swap_page(const backend::cpu_state &cpu) noexcept {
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

            hv_status ensure_msr_swap_page(backend::cpu_state &cpu, lvh_context &sess, uint32_t pcpu_id) noexcept {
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
                    if ((pa & 4095u) != 0) {
                        cpu.msr_swap_pa = pa;
                        cpu.msr_swap_va = va;
                        cpu.msr_swap_allocated_via_host_pages = via_host_pages;
                        (void)release_msr_swap_page(cpu, &sess);
                        cpu.msr_swap_pa = 0;
                        cpu.msr_swap_va = nullptr;
                        cpu.msr_swap_allocated_via_host_pages = false;
                        return hv_status::hw_fault;
                    }
                    cpu.msr_swap_pa = pa;
                    cpu.msr_swap_va = va;
                    cpu.msr_swap_allocated_via_host_pages = via_host_pages;
                    cpu.msr_swap_owner_pcpu = static_cast<int32_t>(pcpu_id);
                }
                populate_msr_swap_page(cpu);
                return hv_status::ok;
            }

            bool release_msr_bitmap_page(backend::cpu_state &cpu, lvh_context *owner_sess) noexcept {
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

            hv_status ensure_msr_bitmap_page(backend::cpu_state &cpu, lvh_context &sess, uint32_t pcpu_id) noexcept {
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
                    if (!release_msr_bitmap_page(cpu, &sess)) {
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
                cpu.msr_bitmap_pa = pa;
                cpu.msr_bitmap_va = va;
                cpu.msr_bitmap_allocated_via_host_pages = via_host_pages;
                cpu.msr_bitmap_owner_pcpu = static_cast<int32_t>(pcpu_id);
                return hv_status::ok;
            }

            hv_status ensure_current_vmcs_on_pcpu(backend::cpu_state &cpu, pcpu_slot &slot,
                                                  bool allow_l2 = false) noexcept {
                if (!allow_l2 && cpu.nested.l2_active)
                    return hv_status::busy;
                const uint64_t target_pa =
                    (allow_l2 && cpu.nested.l2_active) ? cpu.nested.l2_exec_vmcs_pa : cpu.vmcs_pa;
                if (target_pa == 0u || (!cpu.nested.l2_active && cpu.vmcs_cleared))
                    return hv_status::invalid_state;
                if (cpu.smp.current_pcpu &&
                    cpu.smp.current_pcpu(cpu.smp.ctx) != static_cast<uint32_t>(cpu.pcpu_id))
                    return hv_status::invalid_state;
                auto &sess = *slot.transport.session;
                if (!sess.cpu.active || sess.quarantined)
                    return hv_status::invalid_state;
                if (!slot.transport.current_vmcs) {
                    return (__atomic_load_n(&slot.active_vcpus, __ATOMIC_ACQUIRE) > 1u) ? hv_status::unsupported : hv_status::ok;
                }
                const uint64_t active_pa = slot.transport.current_vmcs(slot.transport.run_ctx);
                if (active_pa == target_pa)
                    return hv_status::ok;
                if (active_pa != 0u) {
                    if (!slot.transport.switch_vmcs)
                        return hv_status::unsupported;
                    if (!slot.transport.switch_vmcs(slot.transport.run_ctx, active_pa, target_pa))
                        return hv_status::hw_fault;
                    if (allow_l2 && cpu.nested.l2_active)
                        cpu.l2_vmcs_hw_pa = target_pa;
                    return hv_status::ok;
                }
                if (!sess.owner.vmptrld)
                    return hv_status::unsupported;
                if (!sess.owner.vmptrld(sess.owner.context, target_pa))
                    return hv_status::hw_fault;
                if (allow_l2 && cpu.nested.l2_active)
                    cpu.l2_vmcs_hw_pa = target_pa;
                return hv_status::ok;
            }

            void sync_gprs_to_native(const hv_gprs &in, uint64_t *native_gpr) noexcept {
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

            void sync_gprs_from_native(hv_gprs &out, const uint64_t *native_gpr) noexcept {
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

            bool msr_swap_call_fn(void *raw) noexcept {
                auto *cpu = static_cast<backend::cpu_state *>(raw);
                if (!cpu || !cpu->remote_call.sess)
                    return false;
                if (auto *slot = find_registered_pcpu(cpu->pcpu_id)) {
                    if (ensure_current_vmcs_on_pcpu(*cpu, *slot) != hv_status::ok)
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

            bool vmclear_call_fn(void *raw) noexcept {
                auto *cpu = static_cast<backend::cpu_state *>(raw);
                if (!cpu || !cpu->remote_call.sess || !cpu->remote_call.sess->owner.vmclear)
                    return false;
                if (!cpu->remote_call.skip_snapshot &&
                    cpu->remote_call.vmcs_pa == cpu->vmcs_pa && !cpu->nested.l2_active) {
                    auto *slot = find_registered_pcpu(cpu->pcpu_id);
                    if (!slot || !slot->transport.vmread ||
                        ensure_current_vmcs_on_pcpu(*cpu, *slot) != hv_status::ok ||
                        !snapshot_live_vmcs(*slot, *cpu, true)) {
                        cpu->remote_call.snapshot_failed = true;
                        return false;
                    }
                    sync_gprs_from_native(cpu->gprs, cpu->native_gpr);
                }
                return cpu->remote_call.sess->owner.vmclear(cpu->remote_call.sess->owner.context,
                                                            cpu->remote_call.vmcs_pa);
            }

            bool bind_call_fn(void *raw) noexcept {
                auto *cpu = static_cast<backend::cpu_state *>(raw);
                if (!cpu || !cpu->remote_call.sess)
                    return false;
                auto *sess = cpu->remote_call.sess;
                if (!sess->cpu.active || !cpu->vmcs_pa || !sess->owner.vmclear || !sess->owner.vmptrld)
                    return false;
                if (!sess->owner.vmclear(sess->owner.context, cpu->vmcs_pa))
                    return false;
                if (cpu->native_resume)
                    *cpu->native_resume = 0u;
                auto *slot = find_registered_pcpu(static_cast<int32_t>(cpu->remote_call.pcpu_id));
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
                if (!fault_rebind_ok || !sync_full_vmcs(sess->owner, sess->host, *cpu)) {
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

            bool sync_l2_vmcs_call_fn(void *raw) noexcept {
                auto *cpu = static_cast<backend::cpu_state *>(raw);
                if (!cpu || !cpu->remote_call.sess)
                    return false;
                auto *sess = cpu->remote_call.sess;
                const uint64_t l2_pa = cpu->remote_call.vmcs_pa;
                if (!sess->cpu.active || !l2_pa || !sess->owner.vmclear || !sess->owner.vmptrld ||
                    cpu->remote_call.pcpu_id >= backend::kMaxPcpus)
                    return false;
                auto &l2s = g_l2_sync[cpu->remote_call.pcpu_id];
                const auto &cfg = l2s.cfg;
                auto *slot = find_registered_pcpu(static_cast<int32_t>(cpu->remote_call.pcpu_id));
                const uint64_t prev_pa = (slot && slot->transport.current_vmcs && slot->transport.run_ctx)
                                             ? slot->transport.current_vmcs(slot->transport.run_ctx)
                                             : 0u;
                if (l2_pa != cpu->l2_vmcs_cleared_pa) {
                    if (!sess->owner.vmclear(sess->owner.context, l2_pa))
                        return false;
                    cpu->l2_vmcs_cleared_pa = l2_pa;
                    cpu->l2_launched = false;
                }
                if (prev_pa != 0u && prev_pa != l2_pa) {
                    if (!slot->transport.switch_vmcs ||
                        !slot->transport.switch_vmcs(slot->transport.run_ctx, prev_pa, l2_pa))
                        return false;
                } else {
                    if (!sess->owner.vmptrld(sess->owner.context, l2_pa))
                        return false;
                }
                cpu->l2_vmcs_hw_pa = l2_pa;

                const auto &ops = sess->owner;
                uint32_t pin_desired = cfg.has_controls ? cfg.pin_controls : 0u;
                if (cfg.has_preempt_timer)
                    pin_desired |= (UINT32_C(1) << 6);
                const uint32_t pin_ctls =
                    adjust_vmx_control(ops, kMsrVmxPinbasedCtls, kMsrVmxTruePinbasedCtls, pin_desired);
                uint32_t exit_desired =
                    (UINT32_C(1) << 9) | (UINT32_C(1) << 15) | (UINT32_C(1) << 18) | (UINT32_C(1) << 20);
                if (cfg.has_controls)
                    exit_desired |= cfg.exit_controls;
                const uint32_t exit_ctls =
                    adjust_vmx_control(ops, kMsrVmxExitCtls, kMsrVmxTrueExitCtls, exit_desired);
                uint32_t entry_desired = (UINT32_C(1) << 14) | (UINT32_C(1) << 15);
                if (cfg.has_controls)
                    entry_desired |= (cfg.entry_controls & ~(UINT32_C(1) << 9));
                if ((cfg.sregs.efer & (UINT64_C(1) << 10)) != 0u)
                    entry_desired |= (UINT32_C(1) << 9);
                const uint32_t entry_ctls =
                    adjust_vmx_control(ops, kMsrVmxEntryCtls, kMsrVmxTrueEntryCtls, entry_desired);
                const bool l1_ept = cfg.has_controls && (cfg.proc_controls2 & (1u << 1)) != 0u &&
                                    cfg.has_eptp && cfg.eptp != 0u;
                uint64_t eptp = cpu->eptp;
                auto *existing_e02 = l2_ept02_find(*cpu);
                const bool need_detach =
                    (!l1_ept && existing_e02 != nullptr) ||
                    (l1_ept && existing_e02 != nullptr &&
                     (existing_e02->tree.poisoned || existing_e02->eptp12 != cfg.eptp));
                if (need_detach && !vmcs_write(ops, kVmcsEptp, cpu->eptp)) {
                    if (prev_pa != 0u && prev_pa != l2_pa && slot && slot->transport.switch_vmcs)
                        (void)slot->transport.switch_vmcs(slot->transport.run_ctx, l2_pa, prev_pa);
                    return false;
                }
                if (l1_ept) {
                    if (!l2_ept02_ensure(*cpu, cfg.eptp)) {
                        if (prev_pa != 0u && prev_pa != l2_pa && slot && slot->transport.switch_vmcs)
                            (void)slot->transport.switch_vmcs(slot->transport.run_ctx, l2_pa, prev_pa);
                        return false;
                    }
                    auto *e02 = l2_ept02_find(*cpu);
                    if (!e02)
                        return false;
                    eptp = e02->tree.eptp;
                } else if (!l2_ept02_destroy(*cpu)) {
                    if (prev_pa != 0u && prev_pa != l2_pa && slot && slot->transport.switch_vmcs)
                        (void)slot->transport.switch_vmcs(slot->transport.run_ctx, l2_pa, prev_pa);
                    return false;
                }
                const uint64_t cr0_shadow =
                    (cfg.cr0_read_shadow != 0u || cfg.cr0_mask != 0u) ? cfg.cr0_read_shadow : cfg.sregs.cr0;
                const uint64_t cr4_shadow =
                    (cfg.cr4_read_shadow != 0u || cfg.cr4_mask != 0u) ? cfg.cr4_read_shadow : cfg.sregs.cr4;

                bool ok =
                    write_host_state_to_vmcs(ops, sess->host) &&
                    vmcs_write(ops, kVmcsLinkPtr, UINT64_MAX) &&
                    vmcs_write(ops, kVmcsPinControls, pin_ctls) &&
                    vmcs_write(ops, kVmcsExceptionBitmap, cfg.exception_bitmap) &&
                    vmcs_write(ops, kVmcsExitControls, exit_ctls) &&
                    vmcs_write(ops, kVmcsEntryControls, entry_ctls) &&
                    vmcs_write(ops, kVmcsGuestActivityState, cfg.activity_state) &&
                    vmcs_write(ops, kVmcsGuestInterruptibility, cfg.interruptibility) &&
                    vmcs_write(ops, kVmcsCr0Mask, cfg.cr0_mask) &&
                    vmcs_write(ops, kVmcsCr4Mask, cfg.cr4_mask) &&
                    vmcs_write(ops, kVmcsCr0ReadShadow, cr0_shadow) &&
                    vmcs_write(ops, kVmcsCr4ReadShadow, cr4_shadow) &&
                    vmcs_write(ops, kVmcsEptp, eptp) &&
                    (!cfg.has_preempt_timer || vmcs_write(ops, kVmcsGuestPreemptTimer, cfg.preempt_timer)) &&
                    vmcs_write(ops, kVmcsGuestPat, cpu->msr_pat) &&
                    write_regs_to_vmcs(ops, cfg.gprs) &&
                    write_sregs_to_vmcs(ops, cfg.sregs) &&
                    write_controls_to_vmcs(ops, *cpu, cpu->controls, false, false) &&
                    write_msr_swap_to_vmcs(ops, *cpu);
                if (ok && cfg.has_controls && slot) {
                    uint64_t cur_pri = 0u, cur_sec = 0u;
                    if (vmcs_read_u64(*slot, kVmcsPrimaryControls, cur_pri)) {
                        const uint32_t merged_pri = adjust_vmx_control(
                            ops, kMsrVmxProcbasedCtls, kMsrVmxTrueProcbasedCtls,
                            static_cast<uint32_t>(cur_pri) | cfg.proc_controls);
                        ok = vmcs_write(ops, kVmcsPrimaryControls, merged_pri);
                    }
                    if (ok && vmcs_read_u64(*slot, kVmcsSecondaryControls, cur_sec)) {
                        const uint32_t merged_sec = adjust_vmx_control(
                            ops, kMsrVmxProcbasedCtls2, kMsrVmxProcbasedCtls2,
                            static_cast<uint32_t>(cur_sec) | cfg.proc_controls2);
                        ok = vmcs_write(ops, kVmcsSecondaryControls, merged_sec);
                    }
                }
                if (ok) {
                    if (cfg.has_entry_intr && (cfg.entry_intr_info & (UINT32_C(1) << 31)) != 0u) {
                        ok = vmcs_write(ops, kVmcsEntryIntrInfo, cfg.entry_intr_info) &&
                             vmcs_write(ops, kVmcsEntryErrCode, cfg.entry_err_code) &&
                             vmcs_write(ops, kVmcsEntryInsnLen, cfg.entry_insn_len);
                    } else {
                        ok = vmcs_write(ops, kVmcsEntryIntrInfo, 0u);
                    }
                }
                l2s.has_captured = false;

                const uint64_t restore_pa =
                    (prev_pa != 0u) ? prev_pa : ((!cpu->vmcs_cleared) ? cpu->vmcs_pa : 0u);
                if (restore_pa != 0u && restore_pa != l2_pa) {
                    const bool restored =
                        (prev_pa != 0u && slot && slot->transport.switch_vmcs)
                            ? slot->transport.switch_vmcs(slot->transport.run_ctx, l2_pa, restore_pa)
                            : sess->owner.vmptrld(sess->owner.context, restore_pa);
                    if (!restored) {
                        cpu->remote_call.vmcs_active_on_fail = true;
                        return false;
                    }
                }
                return ok;
            }

        }  // namespace

        void backend::cpu_set_host_ops(cpu_state &cpu, const host_ops &host) noexcept {
            cpu.smp = host.smp;
            cpu.pages = host.pages;
        }

        hv_status backend::cpu_init(cpu_state &cpu, uint32_t vcpu_id, uint64_t root_token) noexcept {
            if (root_token == 0)
                return hv_status::invalid_arg;
            cpu = {};
            cpu.vcpu_id = vcpu_id;
            cpu.pcpu_id = -1;
            cpu.vmcs_owner_pcpu = -1;
            cpu.vmcs_active_pcpu = -1;
            cpu.l2_vmcs_active_pcpu = -1;
            cpu.unconfirmed_pcpu = -1;
            cpu.msr_swap_owner_pcpu = -1;
            cpu.ept_slot_idx = -1;
            cpu.next_call_token = 1u;
            cpu.xstate_required_mask = kHvXstateCapXcr0;
            init_default_xstate(cpu.xstate);
            cpu.eptp = root_token;
            cpu.msr_pat = 0x0007040600070406ull;
            {
                spin_guard lk(g_ept_table_lock);
                for (size_t i = 0; i < kMaxEptSpaces; ++i) {
                    auto &es = g_ept_spaces[i];
                    if (es.state == ept_space_slot::kStateFree || es.state == ept_space_slot::kStateClaiming)
                        continue;
                    if (es.ept_constructed && es.root_token == root_token) {
                        if (es.state != ept_space_slot::kStateActive || es.ept_obj().closing() ||
                            es.ept_obj().failed())
                            return hv_status::invalid_state;
                        __atomic_add_fetch(&es.attached_vcpus, 1u, __ATOMIC_ACQ_REL);
                        cpu.ept_slot_idx = static_cast<int32_t>(i);
                        cpu.ept_tracked = true;
                        break;
                    }
                }
            }
            return hv_status::ok;
        }

        hv_status backend::cpu_destroy(cpu_state &cpu) noexcept {
            if (cpu.running || cpu.nested.l2_active)
                return hv_status::busy;
            if (!check_unconfirmed_retired(cpu))
                return hv_status::hw_fault;
            if (cpu.pcpu_id >= 0)
                return hv_status::busy;
            if (!l2_ept02_destroy(cpu))
                return hv_status::hw_fault;
            if (cpu.vmcs_active_pcpu >= 0) {
                auto *active_slot = find_registered_pcpu(cpu.vmcs_active_pcpu);
                if (!active_slot || !active_slot->transport.session ||
                    !active_slot->transport.session->owner.vmclear)
                    return hv_status::hw_fault;
                cpu.remote_call = {};
                cpu.remote_call.sess = active_slot->transport.session;
                cpu.remote_call.vmcs_pa = cpu.vmcs_pa;
                cpu.remote_call.skip_snapshot = true;
                const auto vst = run_on_pcpu(cpu, static_cast<uint32_t>(cpu.vmcs_active_pcpu),
                                             &vmclear_call_fn, &cpu);
                if (vst != hv_status::ok)
                    return hv_status::hw_fault;
                cpu.vmcs_active_pcpu = -1;
                if (__atomic_load_n(&active_slot->uncleared_vmcs, __ATOMIC_ACQUIRE) > 0u)
                    __atomic_sub_fetch(&active_slot->uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
                if (__atomic_load_n(&active_slot->uncleared_vmcs, __ATOMIC_ACQUIRE) == 0u && !active_slot->permanent_quarantine)
                    active_slot->transport.session->quarantined = false;
            }
            if (cpu.l2_vmcs_active_pcpu >= 0) {
                auto *l2_slot = find_registered_pcpu(cpu.l2_vmcs_active_pcpu);
                if (!l2_slot || !l2_slot->transport.session ||
                    !l2_slot->transport.session->owner.vmclear || cpu.l2_vmcs_hw_pa == 0u)
                    return hv_status::hw_fault;
                cpu.remote_call = {};
                cpu.remote_call.sess = l2_slot->transport.session;
                cpu.remote_call.vmcs_pa = cpu.l2_vmcs_hw_pa;
                cpu.remote_call.skip_snapshot = true;
                const auto l2st = run_on_pcpu(cpu, static_cast<uint32_t>(cpu.l2_vmcs_active_pcpu),
                                              &vmclear_call_fn, &cpu);
                if (l2st != hv_status::ok)
                    return hv_status::hw_fault;
                cpu.l2_vmcs_hw_pa = 0u;
                cpu.l2_vmcs_active_pcpu = -1;
                if (__atomic_load_n(&l2_slot->uncleared_vmcs, __ATOMIC_ACQUIRE) > 0u)
                    __atomic_sub_fetch(&l2_slot->uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
                if (__atomic_load_n(&l2_slot->uncleared_vmcs, __ATOMIC_ACQUIRE) == 0u && !l2_slot->permanent_quarantine)
                    l2_slot->transport.session->quarantined = false;
            }
            if (cpu.msr_bitmap_pa != 0) {
                auto *bslot = find_registered_pcpu(cpu.msr_bitmap_owner_pcpu);
                lvh_context *bowner_sess = bslot ? bslot->transport.session : nullptr;
                if (!release_msr_bitmap_page(cpu, bowner_sess))
                    return hv_status::hw_fault;
                cpu.msr_bitmap_pa = 0;
                cpu.msr_bitmap_va = nullptr;
                cpu.msr_bitmap_allocated_via_host_pages = false;
                cpu.msr_bitmap_owner_pcpu = -1;
            }
            if (cpu.msr_swap_pa != 0) {
                auto *mslot = find_registered_pcpu(cpu.msr_swap_owner_pcpu);
                lvh_context *mowner_sess = mslot ? mslot->transport.session : nullptr;
                if (!release_msr_swap_page(cpu, mowner_sess))
                    return hv_status::hw_fault;
                cpu.msr_swap_pa = 0;
                cpu.msr_swap_va = nullptr;
                cpu.msr_swap_allocated_via_host_pages = false;
                cpu.msr_swap_owner_pcpu = -1;
            }
            if (cpu.vmcs_pa != 0) {
                auto *slot = find_registered_pcpu(cpu.vmcs_owner_pcpu);
                lvh_context *owner_sess = slot ? slot->transport.session : nullptr;
                if (!release_vmcs_page(cpu, owner_sess))
                    return hv_status::hw_fault;
                untrack_owned_vmcs_page(cpu.vmcs_pa);
                if (slot && __atomic_load_n(&slot->owned_vmcs, __ATOMIC_ACQUIRE) > 0u)
                    __atomic_sub_fetch(&slot->owned_vmcs, 1u, __ATOMIC_ACQ_REL);
                cpu.vmcs_pa = 0;
                cpu.vmcs_va = nullptr;
                cpu.vmcs_allocated_via_host_pages = false;
                cpu.vmcs_owner_pcpu = -1;
            }
            if (cpu.ept_tracked) {
                if (auto *es = tracked_ept_slot(cpu)) {
                    if (__atomic_load_n(&es->attached_vcpus, __ATOMIC_ACQUIRE) > 0u)
                        __atomic_sub_fetch(&es->attached_vcpus, 1u, __ATOMIC_ACQ_REL);
                }
                cpu.ept_slot_idx = -1;
                cpu.ept_tracked = false;
            }
            cpu = {};
            cpu.pcpu_id = -1;
            cpu.vmcs_owner_pcpu = -1;
            cpu.vmcs_active_pcpu = -1;
            cpu.unconfirmed_pcpu = -1;
            cpu.msr_swap_owner_pcpu = -1;
            cpu.ept_slot_idx = -1;
            cpu.next_call_token = 1u;
            return hv_status::ok;
        }

        hv_status backend::cpu_can_bind(const cpu_state &cpu, uint32_t pcpu_id) noexcept {
            if (cpu.running || cpu.nested.l2_active)
                return hv_status::busy;
            if (cpu.eptp == 0 || cpu.vmcs_active_pcpu >= 0 || cpu.l2_vmcs_active_pcpu >= 0 ||
                cpu.unconfirmed_call_token != 0)
                return hv_status::invalid_state;
            if (cpu.pcpu_id >= 0 && static_cast<uint32_t>(cpu.pcpu_id) != pcpu_id && cpu.vmcs_pa != 0) {
                if (const auto *src_slot = find_registered_pcpu(cpu.pcpu_id);
                    src_slot && src_slot->transport.session &&
                    src_slot->transport.session->vmcs.page == cpu.vmcs_pa &&
                    src_slot->transport.session->vmcs.borrowed)
                    return hv_status::busy;
            }
            if (pcpu_id >= kMaxPcpus)
                return hv_status::invalid_arg;
            spin_guard lk(g_pcpu_table_lock);
            const auto &slot = g_pcpus[pcpu_id];
            if (slot.state != pcpu_slot::kStateRegistered || !slot.transport.session)
                return hv_status::unsupported;
            if (slot.ctrl_busy != 0u)
                return hv_status::busy;
            const auto &sess = *slot.transport.session;
            if (!sess.cpu.active || sess.quarantined)
                return hv_status::invalid_state;
            const uint64_t slot_xstate_cap = effective_pcpu_xstate_cap(slot);
            if ((cpu.xstate_required_mask & ~slot_xstate_cap) != 0)
                return hv_status::unsupported;
            return hv_status::ok;
        }

        hv_status backend::cpu_bind(cpu_state &cpu, uint32_t pcpu_id) noexcept {
            if (cpu.running || cpu.nested.l2_active)
                return hv_status::busy;
            if (cpu.eptp == 0 || cpu.vmcs_active_pcpu >= 0 || cpu.unconfirmed_call_token != 0)
                return hv_status::invalid_state;
            if (cpu.pcpu_id >= 0 && static_cast<uint32_t>(cpu.pcpu_id) != pcpu_id && cpu.vmcs_pa != 0) {
                if (const auto *src_slot = find_registered_pcpu(cpu.pcpu_id);
                    src_slot && src_slot->transport.session &&
                    src_slot->transport.session->vmcs.page == cpu.vmcs_pa &&
                    src_slot->transport.session->vmcs.borrowed)
                    return hv_status::busy;
            }
            if (pcpu_id >= kMaxPcpus)
                return hv_status::invalid_arg;
            pcpu_slot *slot_ptr = nullptr;
            lvh_context *sess_ptr = nullptr;
            {
                spin_guard lk(g_pcpu_table_lock);
                auto &slot = g_pcpus[pcpu_id];
                if (slot.state != pcpu_slot::kStateRegistered || !slot.transport.session)
                    return hv_status::unsupported;
                if (slot.ctrl_busy != 0u)
                    return hv_status::busy;
                auto &sess = *slot.transport.session;
                if (!sess.cpu.active || sess.quarantined)
                    return hv_status::invalid_state;
                const uint64_t slot_xstate_cap = effective_pcpu_xstate_cap(slot);
                if ((cpu.xstate_required_mask & ~slot_xstate_cap) != 0)
                    return hv_status::unsupported;
                __atomic_add_fetch(&slot.active_vcpus, 1u, __ATOMIC_ACQ_REL);
                slot_ptr = &slot;
                sess_ptr = &sess;
            }
            struct bind_pin_guard {
                pcpu_slot *slot{};
                ~bind_pin_guard() noexcept {
                    if (slot && __atomic_load_n(&slot->active_vcpus, __ATOMIC_ACQUIRE) > 0u)
                        __atomic_sub_fetch(&slot->active_vcpus, 1u, __ATOMIC_ACQ_REL);
                }
                void commit() noexcept { slot = nullptr; }
            } pin_guard{slot_ptr};
            auto &slot = *slot_ptr;
            auto &sess = *sess_ptr;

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
                    if (!release_vmcs_page(cpu, &sess)) {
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

            const auto mst = ensure_msr_swap_page(cpu, sess, pcpu_id);
            if (mst != hv_status::ok)
                return mst;
            const bool msr_bitmap_allocated_here = (cpu.msr_bitmap_pa == 0u);
            const auto bmst = ensure_msr_bitmap_page(cpu, sess, pcpu_id);
            if (bmst != hv_status::ok) {
                if (allocated_here && release_vmcs_page(cpu, &sess)) {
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
            const auto bst = run_on_pcpu(cpu, pcpu_id, &bind_call_fn, &cpu);
            if (bst != hv_status::ok) {
                if (cpu.unconfirmed_call_token != 0 || cpu.remote_call.vmcs_active_on_fail) {
                    cpu.vmcs_active_pcpu = static_cast<int32_t>(pcpu_id);
                    __atomic_add_fetch(&slot.uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
                    sess.quarantined = true;
                } else if (bst == hv_status::unsupported || bst == hv_status::invalid_state ||
                           bst == hv_status::busy) {
                    if (msr_bitmap_allocated_here && cpu.msr_bitmap_pa != 0u &&
                        release_msr_bitmap_page(cpu, &sess)) {
                        cpu.msr_bitmap_pa = 0;
                        cpu.msr_bitmap_va = nullptr;
                        cpu.msr_bitmap_allocated_via_host_pages = false;
                        cpu.msr_bitmap_owner_pcpu = -1;
                    }
                    if (allocated_here && release_vmcs_page(cpu, &sess)) {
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
            if (auto *es = tracked_ept_slot(cpu))
                __atomic_add_fetch(&es->bound_vcpus, 1u, __ATOMIC_ACQ_REL);
            return hv_status::ok;
        }

        static hv_status cpu_unbind_impl(backend::cpu_state &cpu, bool skip_snapshot) noexcept {
            if (cpu.running || cpu.nested.l2_active)
                return hv_status::busy;
            if (!check_unconfirmed_retired(cpu))
                return hv_status::hw_fault;
            if (cpu.pcpu_id < 0)
                return hv_status::invalid_state;
            auto *slot = find_registered_pcpu(cpu.pcpu_id);
            if (!slot)
                return hv_status::unsupported;
            auto &sess = *slot->transport.session;
            if (!sess.cpu.active || (sess.quarantined && cpu.vmcs_active_pcpu != cpu.pcpu_id))
                return hv_status::invalid_state;

            if (cpu.l2_vmcs_hw_pa != 0u) {
                cpu.remote_call = {};
                cpu.remote_call.sess = &sess;
                cpu.remote_call.vmcs_pa = cpu.l2_vmcs_hw_pa;
                cpu.remote_call.skip_snapshot = true;
                const auto l2st = run_on_pcpu(cpu, static_cast<uint32_t>(cpu.pcpu_id), &vmclear_call_fn, &cpu);
                if (l2st != hv_status::ok) {
                    if (cpu.unconfirmed_call_token != 0) {
                        if (cpu.l2_vmcs_active_pcpu < 0) {
                            cpu.l2_vmcs_active_pcpu = cpu.pcpu_id;
                            __atomic_add_fetch(&slot->uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
                            sess.quarantined = true;
                        }
                    }
                    return hv_status::hw_fault;
                }
                cpu.l2_vmcs_hw_pa = 0u;
                if (cpu.l2_vmcs_active_pcpu == cpu.pcpu_id) {
                    cpu.l2_vmcs_active_pcpu = -1;
                    if (__atomic_load_n(&slot->uncleared_vmcs, __ATOMIC_ACQUIRE) > 0u)
                        __atomic_sub_fetch(&slot->uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
                    if (__atomic_load_n(&slot->uncleared_vmcs, __ATOMIC_ACQUIRE) == 0u && !slot->permanent_quarantine)
                        sess.quarantined = false;
                }
            }
            cpu.l2_vmcs_cleared_pa = 0u;
            cpu.l2_launched = false;

            if (cpu.vmcs_pa != 0 && !cpu.vmcs_cleared) {
                cpu.remote_call = {};
                cpu.remote_call.sess = &sess;
                cpu.remote_call.vmcs_pa = cpu.vmcs_pa;
                cpu.remote_call.skip_snapshot = skip_snapshot;
                const auto vst = run_on_pcpu(cpu, static_cast<uint32_t>(cpu.pcpu_id), &vmclear_call_fn, &cpu);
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
            if (auto *es = tracked_ept_slot(cpu)) {
                if (__atomic_load_n(&es->bound_vcpus, __ATOMIC_ACQUIRE) > 0u)
                    __atomic_sub_fetch(&es->bound_vcpus, 1u, __ATOMIC_ACQ_REL);
            }
            cpu.pcpu_id = -1;
            cpu.vmcs_cleared = false;
            return hv_status::ok;
        }

        hv_status backend::cpu_unbind(cpu_state &cpu) noexcept {
            return cpu_unbind_impl(cpu, false);
        }

        hv_status backend::cpu_unbind_for_destroy(cpu_state &cpu) noexcept {
            return cpu_unbind_impl(cpu, true);
        }

        hv_status backend::cpu_get_regs(cpu_state &cpu, hv_gprs &out) noexcept {
            sync_gprs_from_native(cpu.gprs, cpu.native_gpr);
            out = cpu.gprs;
            return hv_status::ok;
        }

        hv_status backend::cpu_set_regs(cpu_state &cpu, const hv_gprs &in) noexcept {
            if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
                const auto sw = ensure_current_vmcs_on_pcpu(cpu, *slot);
                if (sw != hv_status::ok)
                    return sw;
                if (!write_regs_to_vmcs(slot->transport.session->owner, in))
                    return hv_status::hw_fault;
            }
            cpu.gprs = in;
            sync_gprs_to_native(in, cpu.native_gpr);
            return hv_status::ok;
        }

        hv_status backend::cpu_commit_scalar_pio(cpu_state &cpu, uint64_t next_rip, uint64_t rax) noexcept {
            auto *slot = find_registered_pcpu(cpu.pcpu_id);
            if (!slot || !cpu.native_gpr || !cpu.native_ctx || cpu.running)
                return hv_status::invalid_state;
            const auto sw = ensure_current_vmcs_on_pcpu(cpu, *slot);
            if (sw != hv_status::ok)
                return sw;
            // The only fallible write in this receipt. Do not replay the
            // cached RSP/RFLAGS; the native accumulator needs no VMCS write.
            if (!vmcs_write(slot->transport.session->owner, kVmcsGuestRip, next_rip))
                return hv_status::hw_fault;
            cpu.gprs.rip = next_rip;
            cpu.gprs.rax = rax;
            cpu.native_gpr[0] = rax;
            return hv_status::ok;
        }

        hv_status backend::cpu_get_sregs(cpu_state &cpu, hv_sregs &out) noexcept {
            out = cpu.sregs;
            return hv_status::ok;
        }

        hv_status backend::cpu_set_sregs(cpu_state &cpu, const hv_sregs &in) noexcept {
            if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
                const auto sw = ensure_current_vmcs_on_pcpu(cpu, *slot);
                if (sw != hv_status::ok)
                    return sw;
                if (!write_sregs_to_vmcs(slot->transport.session->owner, in))
                    return hv_status::hw_fault;
            }
            cpu.sregs = in;
            return hv_status::ok;
        }

        hv_status backend::cpu_get_msr(cpu_state &cpu, uint32_t msr, uint64_t &val) noexcept {
            switch (msr) {
                case kMsrStar: val = cpu.msr_star; return hv_status::ok;
                case kMsrLstar: val = cpu.msr_lstar; return hv_status::ok;
                case kMsrCstar: val = cpu.msr_cstar; return hv_status::ok;
                case kMsrSfmask: val = cpu.msr_sfmask; return hv_status::ok;
                case kMsrKernelGsBase: val = cpu.msr_kernel_gs_base; return hv_status::ok;
                case kMsrTscAux: val = cpu.msr_tsc_aux; return hv_status::ok;
                case kMsrPat: val = cpu.msr_pat; return hv_status::ok;
                case kMsrApicBase: val = cpu.msr_apic_base; return hv_status::ok;
                case kMsrSysenterCs: val = cpu.sregs.sysenter_cs; return hv_status::ok;
                case kMsrSysenterEsp: val = cpu.sregs.sysenter_esp; return hv_status::ok;
                case kMsrSysenterEip: val = cpu.sregs.sysenter_eip; return hv_status::ok;
                default: return hv_status::unsupported;
            }
        }

        hv_status backend::cpu_set_msr(cpu_state &cpu, uint32_t msr, uint64_t val) noexcept {
            if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
                if (!slot->transport.session->cpu.active || slot->transport.session->quarantined)
                    return hv_status::invalid_state;
            }
            if (msr == kMsrPat || msr == kMsrSysenterCs || msr == kMsrSysenterEsp || msr == kMsrSysenterEip) {
                const uint32_t vmcs_field =
                    (msr == kMsrPat) ? kVmcsGuestPat :
                    (msr == kMsrSysenterCs) ? kVmcsGuestSysenterCs :
                    (msr == kMsrSysenterEsp) ? kVmcsGuestSysenterEsp : kVmcsGuestSysenterEip;
                const uint64_t stored_val = (msr == kMsrSysenterCs) ? (val & UINT64_C(0xffffffff)) : val;
                if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
                    const auto sw = ensure_current_vmcs_on_pcpu(cpu, *slot);
                    if (sw != hv_status::ok)
                        return sw;
                    if (!vmcs_write(slot->transport.session->owner, vmcs_field, stored_val))
                        return hv_status::hw_fault;
                }
                if (msr == kMsrPat)
                    cpu.msr_pat = stored_val;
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
                default: return hv_status::unsupported;
            }
        }

        hv_status backend::cpu_get_xstate(cpu_state &cpu, hv_xstate &out) noexcept {
            if (cpu.running)
                return hv_status::busy;
            if (cpu.eptp == 0)
                return hv_status::invalid_state;
            out = cpu.xstate;
            out.layout_version = kHvXstateLayoutV1;
            out.reserved = 0u;
            if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
                out.supported_mask = effective_pcpu_xstate_cap(*slot);
            } else {
                out.supported_mask = kHvXstateCapXcr0 | kHvXstateCapFxsave | (cpu.xstate_required_mask & kHvXstateCapXss);
            }
            return hv_status::ok;
        }

        hv_status backend::cpu_set_xstate(cpu_state &cpu, const hv_xstate &in) noexcept {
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
            if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
                if (!slot->transport.session->cpu.active || slot->transport.session->quarantined)
                    return hv_status::invalid_state;
                const uint64_t cap = effective_pcpu_xstate_cap(*slot);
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

        hv_status backend::cpu_set_msr_swap_list(cpu_state &cpu, const hv_msr_swap_entry *entry_load,
                                                 size_t entry_count, const hv_msr_swap_entry *exit_store,
                                                 size_t exit_count) noexcept {
            if (cpu.running || cpu.nested.l2_active)
                return hv_status::busy;
            if (!check_unconfirmed_retired(cpu))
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

            if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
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
                const auto pst = ensure_msr_swap_page(cpu, sess, static_cast<uint32_t>(cpu.pcpu_id));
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
                const auto wst = run_on_pcpu(cpu, static_cast<uint32_t>(cpu.pcpu_id), &msr_swap_call_fn, &cpu);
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
                    populate_msr_swap_page(cpu);
                    return wst;
                }
            }
            return hv_status::ok;
        }

        hv_status backend::cpu_nested_sync_l2_vmcs(cpu_state &cpu, uint64_t l2_exec_vmcs_pa,
                                                   const hv_gprs &l2_gprs, const hv_sregs &l2_sregs) noexcept {
            if (cpu.running || cpu.nested.l2_active)
                return hv_status::busy;
            if (!check_unconfirmed_retired(cpu))
                return hv_status::hw_fault;
            if (cpu.eptp == 0)
                return hv_status::invalid_state;
            if (cpu.pcpu_id < 0)
                return hv_status::not_bound;
            if (l2_exec_vmcs_pa == 0 || (l2_exec_vmcs_pa & 4095u) != 0 || l2_exec_vmcs_pa == cpu.vmcs_pa)
                return hv_status::invalid_arg;
            auto *slot = find_registered_pcpu(cpu.pcpu_id);
            if (!slot)
                return hv_status::unsupported;
            auto &sess = *slot->transport.session;
            if (!sess.cpu.active || sess.quarantined)
                return hv_status::invalid_state;
            g_l2_sync[static_cast<size_t>(cpu.pcpu_id)].cfg = {};
            g_l2_sync[static_cast<size_t>(cpu.pcpu_id)].cfg.gprs = l2_gprs;
            g_l2_sync[static_cast<size_t>(cpu.pcpu_id)].cfg.sregs = l2_sregs;
            g_l2_sync[static_cast<size_t>(cpu.pcpu_id)].cfg.cr0_read_shadow = l2_sregs.cr0;
            g_l2_sync[static_cast<size_t>(cpu.pcpu_id)].cfg.cr4_read_shadow = l2_sregs.cr4;
            cpu.remote_call = {};
            cpu.remote_call.sess = &sess;
            cpu.remote_call.vmcs_pa = l2_exec_vmcs_pa;
            cpu.remote_call.pcpu_id = static_cast<uint32_t>(cpu.pcpu_id);
            const auto st = run_on_pcpu(cpu, static_cast<uint32_t>(cpu.pcpu_id), &sync_l2_vmcs_call_fn, &cpu);
            if (st != hv_status::ok) {
                if (cpu.unconfirmed_call_token != 0 || cpu.remote_call.vmcs_active_on_fail)
                    sess.quarantined = true;
                return st;
            }
            return hv_status::ok;
        }

        hv_status backend::cpu_nested_sync_l2_vmcs_config(cpu_state &cpu, uint64_t l2_exec_vmcs_pa,
                                                          const hv_nested_l2_config &cfg) noexcept {
            if (cpu.running || cpu.nested.l2_active)
                return hv_status::busy;
            if (!check_unconfirmed_retired(cpu))
                return hv_status::hw_fault;
            if (cpu.pcpu_id < 0)
                return hv_status::not_bound;
            if (l2_exec_vmcs_pa == 0 || (l2_exec_vmcs_pa & 4095u) != 0 || l2_exec_vmcs_pa == cpu.vmcs_pa)
                return hv_status::invalid_arg;
            auto *slot = find_registered_pcpu(cpu.pcpu_id);
            if (!slot || !slot->transport.session)
                return hv_status::unsupported;
            auto &sess = *slot->transport.session;
            if (!sess.cpu.active || sess.quarantined)
                return hv_status::invalid_state;
            g_l2_sync[static_cast<size_t>(cpu.pcpu_id)].cfg = cfg;
            cpu.remote_call = {};
            cpu.remote_call.sess = &sess;
            cpu.remote_call.vmcs_pa = l2_exec_vmcs_pa;
            cpu.remote_call.pcpu_id = static_cast<uint32_t>(cpu.pcpu_id);
            const auto st = run_on_pcpu(cpu, static_cast<uint32_t>(cpu.pcpu_id), &sync_l2_vmcs_call_fn, &cpu);
            if (st != hv_status::ok) {
                if (cpu.unconfirmed_call_token != 0 || cpu.remote_call.vmcs_active_on_fail)
                    sess.quarantined = true;
                return st;
            }
            return hv_status::ok;
        }

        hv_status backend::cpu_nested_get_l2_state(const cpu_state &cpu, hv_gprs &out_gprs, hv_sregs &out_sregs,
                                                   uint32_t *out_act, uint32_t *out_intr) noexcept {
            if (cpu.pcpu_id < 0 || static_cast<size_t>(cpu.pcpu_id) >= kMaxPcpus)
                return hv_status::not_bound;
            const auto &l2s = g_l2_sync[static_cast<size_t>(cpu.pcpu_id)];
            if (!l2s.has_captured || !cpu.nested.l2_active || l2s.captured_cpu != &cpu ||
                l2s.captured_vmcs02 != cpu.nested.l2_exec_vmcs_pa)
                return hv_status::invalid_state;
            out_gprs = l2s.captured_gprs;
            out_sregs = l2s.captured_sregs;
            if (out_act)
                *out_act = l2s.captured_activity;
            if (out_intr)
                *out_intr = l2s.captured_interruptibility;
            return hv_status::ok;
        }

        namespace {
            bool restore_l1_host_state_from_vmcs12(backend::cpu_state &cpu, const void *vmcs,
                bool (*peek)(const void *, uint32_t, uint64_t &) noexcept, hv_gprs &regs) noexcept {
                hv_sregs host_sr{};
                if (backend::cpu_get_sregs(cpu, host_sr) != hv_status::ok)
                    return false;
                {
                    uint64_t val = 0u;
                    uint64_t exit_ctls = 0u;
                    (void)peek(vmcs, 0x400cu, exit_ctls);
                    const bool host_64 = (exit_ctls & (UINT64_C(1) << 9)) != 0u;
                    if (peek(vmcs, 0x6c00u, val) && val != 0u)
                        host_sr.cr0 = val;
                    if (peek(vmcs, 0x6c02u, val) && val != 0u)
                        host_sr.cr3 = val;
                    if (peek(vmcs, 0x6c04u, val) && val != 0u)
                        host_sr.cr4 = val;
                    if (peek(vmcs, 0x2c02u, val))
                        host_sr.efer = val;
                    else if (host_64)
                        host_sr.efer |= UINT64_C(0x500);
                    auto load_host_seg = [&](hv_seg &seg, uint32_t sel_field, uint32_t attr_val, bool zero_base) {
                        if (peek(vmcs, sel_field, val)) {
                            seg.selector = static_cast<uint16_t>(val);
                            if (zero_base)
                                seg.base = 0u;
                            seg.limit = 0xffffffffu;
                            seg.attr = (seg.selector != 0u || sel_field == 0x0c04u) ? attr_val : 0x10000u;
                        }
                    };
                    load_host_seg(host_sr.es, 0x0c00u, 0xc093u, true);
                    load_host_seg(host_sr.cs, 0x0c02u, host_64 ? 0xa09bu : 0xc09bu, true);
                    load_host_seg(host_sr.ss, 0x0c04u, 0xc093u, true);
                    load_host_seg(host_sr.ds, 0x0c06u, 0xc093u, true);
                    load_host_seg(host_sr.fs, 0x0c08u, 0xc093u, false);
                    load_host_seg(host_sr.gs, 0x0c0au, 0xc093u, false);
                    load_host_seg(host_sr.tr, 0x0c0cu, 0x008bu, false);
                    if (peek(vmcs, 0x6c06u, val))
                        host_sr.fs.base = val;
                    if (peek(vmcs, 0x6c08u, val))
                        host_sr.gs.base = val;
                    if (peek(vmcs, 0x6c0au, val))
                        host_sr.tr.base = val;
                    if (peek(vmcs, 0x6c0cu, val))
                        host_sr.gdt_base = val;
                    if (peek(vmcs, 0x6c0eu, val))
                        host_sr.idt_base = val;
                    if (backend::cpu_set_sregs(cpu, host_sr) != hv_status::ok)
                        return false;
                }
                uint64_t msr_val = 0u;
                if (peek(vmcs, 0x2c00u, msr_val) && backend::cpu_set_msr(cpu, 0x277u, msr_val) != hv_status::ok)
                    return false;
                if (peek(vmcs, 0x4c00u, msr_val) && backend::cpu_set_msr(cpu, 0x174u, msr_val) != hv_status::ok)
                    return false;
                if (peek(vmcs, 0x6c10u, msr_val) && backend::cpu_set_msr(cpu, 0x175u, msr_val) != hv_status::ok)
                    return false;
                if (peek(vmcs, 0x6c12u, msr_val) && backend::cpu_set_msr(cpu, 0x176u, msr_val) != hv_status::ok)
                    return false;
                uint64_t host_rip = 0u, host_rsp = 0u;
                if (peek(vmcs, 0x6c16u, host_rip) && host_rip != 0u)
                    regs.rip = host_rip;
                if (peek(vmcs, 0x6c14u, host_rsp) && host_rsp != 0u)
                    regs.rsp = host_rsp;
                regs.rflags = UINT64_C(0x2);
                return true;
            }

        }  // namespace

        hv_status backend::cpu_finish_nested_l2(cpu_state &cpu, const hv_exit &ex, void *state,
            bool (*peek)(const void *, uint32_t, uint64_t &) noexcept,
            bool (*store)(void *, uint32_t, uint64_t) noexcept,
            uint64_t (*current)(const void *) noexcept, bool (*returned)(void *) noexcept) noexcept {
            if (cpu.running || !cpu.nested.l2_active || !cpu_on_bound_pcpu(cpu) ||
                !state || !peek || !store || !current || !returned)
                return hv_status::invalid_state;
            // Refuse to write a different selected VMCS12 than the active
            // VMCS02's parent identity. No stale slot or cross-CPU state.
            if (current(state) != cpu.nested.l1_virtual_vmcs_gpa) {
                (void)cpu_nested_drain_l2(cpu);
                return hv_status::invalid_state;
            }
            if ((ex.raw_reason & UINT32_C(0x80000000)) != 0u) {
                if (cpu_nested_drain_l2(cpu) != hv_status::ok)
                    return hv_status::hw_fault;
                hv_gprs regs{};
                if (cpu_get_regs(cpu, regs) != hv_status::ok ||
                    !restore_l1_host_state_from_vmcs12(cpu, state, peek, regs) ||
                    cpu_set_regs(cpu, regs) != hv_status::ok)
                    return hv_status::hw_fault;
                return hv_status::ok;
            }
            hv_gprs l2_gprs{};
            hv_sregs l2_sregs{};
            uint32_t l2_act = 0u, l2_intr = 0u;
            if (cpu_nested_get_l2_state(cpu, l2_gprs, l2_sregs, &l2_act, &l2_intr) != hv_status::ok) {
                (void)cpu_nested_drain_l2(cpu);
                return hv_status::hw_fault;
            }
            const uint32_t basic_reason = ex.raw_reason & 0xffffu;
            const bool need_gpa = (basic_reason == 48u || basic_reason == 49u);
            const bool need_gla = (basic_reason == 48u && (ex.qual & (UINT64_C(1) << 7)) != 0u) ||
                                  (basic_reason == 30u && (ex.qual & 16u) != 0u);
            const bool need_insn_info = ((basic_reason >= 18u && basic_reason <= 27u) ||
                                         basic_reason == 50u || basic_reason == 53u ||
                                         (basic_reason == 30u && (ex.qual & 16u) != 0u));
            const bool need_intr_err = (ex.exit_intr_info & (UINT32_C(1) << 31)) != 0u &&
                                       (ex.exit_intr_info & (UINT32_C(1) << 11)) != 0u;
            const bool need_idt_err = (ex.idt_vec_info & (UINT32_C(1) << 31)) != 0u &&
                                      (ex.idt_vec_info & (UINT32_C(1) << 11)) != 0u;
            constexpr uint32_t kReqExitFields =
                kHvExitValidQual | kHvExitValidInsnLen | kHvExitValidIntrInfo | kHvExitValidIdtVecInfo;
            if ((ex.valid_fields & kReqExitFields) != kReqExitFields ||
                (need_gpa && (ex.valid_fields & kHvExitValidGuestPhys) == 0u) ||
                (need_gla && (ex.valid_fields & kHvExitValidGuestLinear) == 0u) ||
                (need_insn_info && (ex.valid_fields & kHvExitValidInsnInfo) == 0u) ||
                (need_intr_err && (ex.valid_fields & kHvExitValidIntrErr) == 0u) ||
                (need_idt_err && (ex.valid_fields & kHvExitValidIdtVecErr) == 0u)) {
                (void)cpu_nested_drain_l2(cpu);
                return hv_status::hw_fault;
            }
            (void)store(state, 0x4402u, ex.raw_reason);
            (void)store(state, 0x4404u, ex.exit_intr_info);
            (void)store(
                state, 0x4406u, (ex.valid_fields & kHvExitValidIntrErr) != 0u ? ex.exit_intr_err : 0u);
            (void)store(state, 0x4408u, ex.idt_vec_info);
            (void)store(
                state, 0x440au, (ex.valid_fields & kHvExitValidIdtVecErr) != 0u ? ex.idt_vec_err : 0u);
            (void)store(state, 0x6400u, ex.qual);
            (void)store(state, 0x440cu, ex.insn_len);
            (void)store(
                state, 0x440eu, (ex.valid_fields & kHvExitValidInsnInfo) != 0u ? ex.insn_info : 0u);
            (void)store(
                state, 0x640au, (ex.valid_fields & kHvExitValidGuestLinear) != 0u ? ex.guest_linear : 0u);
            (void)store(
                state, 0x2400u, (ex.valid_fields & kHvExitValidGuestPhys) != 0u ? ex.guest_phys : 0u);
            {
                (void)store(state, 0x681eu, l2_gprs.rip);
                (void)store(state, 0x681cu, l2_gprs.rsp);
                (void)store(state, 0x6820u, l2_gprs.rflags);
                (void)store(state, 0x6800u, l2_sregs.cr0);
                (void)store(state, 0x6802u, l2_sregs.cr3);
                (void)store(state, 0x6804u, l2_sregs.cr4);
                (void)store(state, 0x2806u, l2_sregs.efer);
                (void)store(state, 0x681au, l2_sregs.dr7);
                (void)store(state, 0x6816u, l2_sregs.gdt_base);
                (void)store(state, 0x4810u, l2_sregs.gdt_limit);
                (void)store(state, 0x6818u, l2_sregs.idt_base);
                (void)store(state, 0x4812u, l2_sregs.idt_limit);
                (void)store(state, 0x4826u, l2_act);
                (void)store(state, 0x4824u, l2_intr);
                (void)store(state, 0x482au, l2_sregs.sysenter_cs);
                (void)store(state, 0x6824u, l2_sregs.sysenter_esp);
                (void)store(state, 0x6826u, l2_sregs.sysenter_eip);
                auto store_seg = [&](const hv_seg &seg, uint32_t sel, uint32_t lim, uint32_t ar,
                                     uint32_t base) noexcept {
                    (void)store(state, sel, seg.selector);
                    (void)store(state, lim, seg.limit);
                    (void)store(state, ar, seg.attr);
                    (void)store(state, base, seg.base);
                };
                store_seg(l2_sregs.es, 0x0800u, 0x4800u, 0x4814u, 0x6806u);
                store_seg(l2_sregs.cs, 0x0802u, 0x4802u, 0x4816u, 0x6808u);
                store_seg(l2_sregs.ss, 0x0804u, 0x4804u, 0x4818u, 0x680au);
                store_seg(l2_sregs.ds, 0x0806u, 0x4806u, 0x481au, 0x680cu);
                store_seg(l2_sregs.fs, 0x0808u, 0x4808u, 0x481cu, 0x680eu);
                store_seg(l2_sregs.gs, 0x080au, 0x480au, 0x481eu, 0x6810u);
                store_seg(l2_sregs.ldtr, 0x080cu, 0x480cu, 0x4820u, 0x6812u);
                store_seg(l2_sregs.tr, 0x080eu, 0x480eu, 0x4822u, 0x6814u);
            }
            (void)returned(state);
            if (cpu_nested_drain_l2(cpu) != hv_status::ok)
                return hv_status::hw_fault;
            hv_gprs regs{};
            if (cpu_get_regs(cpu, regs) != hv_status::ok)
                return hv_status::hw_fault;
            regs = l2_gprs;
            if (!restore_l1_host_state_from_vmcs12(cpu, state, peek, regs) ||
                cpu_set_regs(cpu, regs) != hv_status::ok)
                return hv_status::hw_fault;
            return hv_status::ok;
        }

        hv_status backend::cpu_nested_clear_l2_vmcs(cpu_state &cpu, uint64_t l2_exec_vmcs_pa) noexcept {
            if (cpu.running || cpu.nested.l2_active)
                return hv_status::busy;
            if (!check_unconfirmed_retired(cpu))
                return hv_status::hw_fault;
            if (l2_exec_vmcs_pa == 0 || (l2_exec_vmcs_pa & 4095u) != 0 || l2_exec_vmcs_pa == cpu.vmcs_pa)
                return hv_status::invalid_arg;
            const int32_t target_pcpu = (cpu.pcpu_id >= 0) ? cpu.pcpu_id : cpu.l2_vmcs_active_pcpu;
            if (target_pcpu >= 0) {
                auto *slot = find_registered_pcpu(target_pcpu);
                if (slot && slot->transport.session && slot->transport.session->cpu.active) {
                    auto &sess = *slot->transport.session;
                    cpu.remote_call = {};
                    cpu.remote_call.sess = &sess;
                    cpu.remote_call.vmcs_pa = l2_exec_vmcs_pa;
                    cpu.remote_call.skip_snapshot = true;
                    const auto st = run_on_pcpu(cpu, static_cast<uint32_t>(target_pcpu), &vmclear_call_fn, &cpu);
                    if (st != hv_status::ok) {
                        if (cpu.unconfirmed_call_token != 0) {
                            if (cpu.l2_vmcs_active_pcpu < 0) {
                                cpu.l2_vmcs_active_pcpu = target_pcpu;
                                __atomic_add_fetch(&slot->uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
                                sess.quarantined = true;
                            }
                        }
                        return hv_status::hw_fault;
                    }
                    if (cpu.l2_vmcs_active_pcpu == target_pcpu) {
                        cpu.l2_vmcs_active_pcpu = -1;
                        if (__atomic_load_n(&slot->uncleared_vmcs, __ATOMIC_ACQUIRE) > 0u)
                            __atomic_sub_fetch(&slot->uncleared_vmcs, 1u, __ATOMIC_ACQ_REL);
                        if (__atomic_load_n(&slot->uncleared_vmcs, __ATOMIC_ACQUIRE) == 0u &&
                            !slot->permanent_quarantine)
                            sess.quarantined = false;
                    }
                }
            }
            if (cpu.l2_vmcs_hw_pa == l2_exec_vmcs_pa)
                cpu.l2_vmcs_hw_pa = 0u;
            if (cpu.l2_vmcs_cleared_pa == l2_exec_vmcs_pa) {
                cpu.l2_vmcs_cleared_pa = 0u;
                cpu.l2_launched = false;
            }
            if (!l2_ept02_destroy(cpu))
                return hv_status::hw_fault;
            return hv_status::ok;
        }

        hv_status backend::cpu_nested_enter_l2(cpu_state &cpu, uint64_t l1_vmcs_gpa, uint64_t l2_exec_vmcs_pa,
                                               bool shadowing, uint64_t shadow_pa) noexcept {
            if (cpu.running || cpu.nested.l2_active)
                return hv_status::busy;
            if (cpu.eptp == 0)
                return hv_status::invalid_state;
            if (cpu.pcpu_id < 0)
                return hv_status::not_bound;
            if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
                if (!slot->transport.session->cpu.active || slot->transport.session->quarantined)
                    return hv_status::invalid_state;
            }
            if (l1_vmcs_gpa == 0 || l2_exec_vmcs_pa == 0 || (l2_exec_vmcs_pa & 4095u) != 0 ||
                l2_exec_vmcs_pa == cpu.vmcs_pa)
                return hv_status::invalid_arg;
            if (shadowing &&
                (shadow_pa == 0 || (shadow_pa & 4095u) != 0 || shadow_pa == cpu.vmcs_pa ||
                 shadow_pa == l2_exec_vmcs_pa))
                return hv_status::invalid_arg;
            if (l2_exec_vmcs_pa != cpu.l2_vmcs_cleared_pa) {
                cpu.l2_vmcs_cleared_pa = l2_exec_vmcs_pa;
                cpu.l2_launched = false;
            }
            if (cpu.native_resume) {
                cpu.saved_l1_resume = *cpu.native_resume;
                *cpu.native_resume = cpu.l2_launched ? 1u : 0u;
            }
            cpu.nested.l1_virtual_vmcs_gpa = l1_vmcs_gpa;
            cpu.nested.l2_exec_vmcs_pa = l2_exec_vmcs_pa;
            cpu.nested.shadow_vmcs_pa = shadowing ? shadow_pa : 0u;
            cpu.nested.shadowing_enabled = shadowing;
            cpu.nested.l2_active = true;
            return hv_status::ok;
        }

        hv_status backend::cpu_nested_invalidate_ept(cpu_state &cpu) noexcept {
            if (cpu.running || cpu.nested.l2_active)
                return hv_status::busy;
            if (auto *e02 = l2_ept02_find(cpu)) {
                if (e02->tree.poisoned || !nested_ept_sparse_reset(&e02->tree))
                    return hv_status::hw_fault;
            }
            return hv_status::ok;
        }

        hv_status backend::cpu_nested_drain_l2(cpu_state &cpu) noexcept {
            if (cpu.running)
                return hv_status::busy;
            const bool was_active = cpu.nested.l2_active;
            if (was_active && cpu.pcpu_id >= 0 && static_cast<size_t>(cpu.pcpu_id) < kMaxPcpus) {
                auto &l2s = g_l2_sync[static_cast<size_t>(cpu.pcpu_id)];
                if (l2s.captured_cpu == &cpu && l2s.captured_vmcs02 == cpu.nested.l2_exec_vmcs_pa)
                    l2s.has_captured = false;
            }
            cpu.nested.l2_active = false;
            cpu.nested.l2_exec_vmcs_pa = 0u;
            cpu.nested.shadowing_enabled = false;
            cpu.nested.shadow_vmcs_pa = 0u;
            if (was_active && cpu.native_resume)
                *cpu.native_resume = cpu.saved_l1_resume;

            return hv_status::ok;
        }

        bool backend::cpu_nested_l2_active(const cpu_state &cpu) noexcept {
            return cpu.nested.l2_active;
        }

        bool backend::cpu_is_quarantined(const cpu_state &cpu) noexcept {
            if (cpu.unconfirmed_call_token != 0 || cpu.vmcs_active_pcpu >= 0)
                return true;
            if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
                if (slot->transport.session && slot->transport.session->quarantined)
                    return true;
            }
            return false;
        }

        bool backend::cpu_on_bound_pcpu(const cpu_state &cpu) noexcept {
            if (cpu.pcpu_id < 0)
                return false;
            if (!cpu.smp.current_pcpu)
                return true;
            return cpu.smp.current_pcpu(cpu.smp.ctx) == static_cast<uint32_t>(cpu.pcpu_id);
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

        hv_status backend::cpu_set_controls(cpu_state &cpu, const hv_cpu_controls &ctrl) noexcept {
            if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
                const auto sw = ensure_current_vmcs_on_pcpu(cpu, *slot);
                if (sw != hv_status::ok)
                    return sw;
                if (!slot->transport.vmread)
                    return hv_status::unsupported;
                uint64_t live_pri = 0u;
                uint64_t live_sec = 0u;
                if (!vmcs_read_u64(*slot, kVmcsPrimaryControls, live_pri) ||
                    !vmcs_read_u64(*slot, kVmcsSecondaryControls, live_sec))
                    return hv_status::hw_fault;
                const uint32_t orig_pri = static_cast<uint32_t>(live_pri);
                const uint32_t orig_sec = static_cast<uint32_t>(live_sec);
                uint32_t primary = orig_pri;
                uint32_t secondary = orig_sec;
                apply_controls_only(primary, secondary, ctrl);
                if (ctrl.intercept_msr) {
                    const bool prev_intercept = cpu.controls.intercept_msr;
                    cpu.controls.intercept_msr = true;
                    const auto bmst = ensure_msr_bitmap_page(cpu, *slot->transport.session,
                                                             static_cast<uint32_t>(cpu.pcpu_id));
                    cpu.controls.intercept_msr = prev_intercept;
                    if (bmst != hv_status::ok)
                        return bmst;
                }
                if (ctrl.intercept_msr && cpu.msr_bitmap_pa != 0u) {
                    if (!vmcs_write(slot->transport.session->owner, kVmcsMsrBitmapAddr, cpu.msr_bitmap_pa))
                        return hv_status::hw_fault;
                    primary |= UINT32_C(1) << 28;
                } else {
                    primary &= ~(UINT32_C(1) << 28);
                }
                if (!vmcs_write(slot->transport.session->owner, kVmcsPrimaryControls, primary))
                    return hv_status::hw_fault;
                if (!vmcs_write(slot->transport.session->owner, kVmcsSecondaryControls, secondary)) {
                    if (!vmcs_write(slot->transport.session->owner, kVmcsPrimaryControls, orig_pri)) {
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

        hv_status backend::cpu_inject_event(cpu_state &cpu, const hv_event &ev) noexcept {
            if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
                const auto sw = ensure_current_vmcs_on_pcpu(cpu, *slot);
                if (sw != hv_status::ok)
                    return sw;
                if (!write_event_to_vmcs(slot->transport.session->owner, ev))
                    return hv_status::hw_fault;
            }
            cpu.pending_event = ev;
            cpu.has_pending_event = true;
            return hv_status::ok;
        }

        hv_status backend::cpu_request_irq_window(cpu_state &cpu, bool enable) noexcept {
            if (auto *slot = find_registered_pcpu(cpu.pcpu_id)) {
                const auto sw = ensure_current_vmcs_on_pcpu(cpu, *slot);
                if (sw != hv_status::ok)
                    return sw;
                if (!slot->transport.vmread)
                    return hv_status::unsupported;
                uint64_t live_pri = 0u;
                if (!vmcs_read_u64(*slot, kVmcsPrimaryControls, live_pri))
                    return hv_status::hw_fault;
                uint32_t primary = static_cast<uint32_t>(live_pri) | (UINT32_C(1) << 31);
                if (enable)
                    primary |= UINT32_C(1) << 2;
                else
                    primary &= ~(UINT32_C(1) << 2);
                if (!vmcs_write(slot->transport.session->owner, kVmcsPrimaryControls, primary))
                    return hv_status::hw_fault;
                cpu.raw_primary_controls = primary;
                uint64_t live_sec = 0u;
                if (vmcs_read_u64(*slot, kVmcsSecondaryControls, live_sec)) {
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

        hv_status backend::cpu_run(cpu_state &cpu, hv_exit &out_exit) noexcept {
            return cpu_run_with_enter(cpu, out_exit, nullptr);
        }

        hv_status backend::cpu_run_with_enter(cpu_state &cpu, hv_exit &out_exit,
                                              bool (*enter_override)(void *)) noexcept {
            out_exit = {};
            if (cpu.running)
                return hv_status::busy;
            if (cpu.pcpu_id < 0 || cpu.eptp == 0)
                return hv_status::not_bound;
            auto *slot = find_registered_pcpu(cpu.pcpu_id);
            const bool use_override = enter_override != nullptr && cpu.native_ctx != nullptr;
            const bool has_direct_enter = slot && slot->transport.enter != nullptr && !use_override;
            const bool has_native_enter =
                slot && (use_override || slot->transport.enter_native != nullptr) && cpu.native_ctx != nullptr;
            if (!slot || !slot->transport.vmread || (!has_direct_enter && !has_native_enter))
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
            struct running_guard {
                cpu_state &c;
                ept_space_slot *es{};
                bool acquired{};

                running_guard(cpu_state &in_c, ept_space_slot *in_es) noexcept : c(in_c), es(in_es) {
                    if (es) {
                        uint32_t cur = __atomic_load_n(&es->exec_state, __ATOMIC_ACQUIRE);
                        for (;;) {
                            if ((cur & ept_space_slot::kExecEditBit) != 0u ||
                                cur >= (ept_space_slot::kExecEditBit - 1u))
                                return;
                            if (__atomic_compare_exchange_n(&es->exec_state, &cur, cur + 1u, false, __ATOMIC_ACQ_REL,
                                                            __ATOMIC_ACQUIRE))
                                break;
                        }
                    }
                    c.running = true;
                    acquired = true;
                }
                ~running_guard() noexcept {
                    if (!acquired)
                        return;
                    if (es)
                        __atomic_sub_fetch(&es->exec_state, 1u, __ATOMIC_ACQ_REL);
                    c.running = false;
                }
                running_guard(const running_guard &) = delete;
                running_guard &operator=(const running_guard &) = delete;
            };
            auto *const ept_slot = tracked_ept_slot(cpu);
            if (cpu.ept_tracked && !ept_slot)
                return hv_status::invalid_state;
            running_guard run_guard(cpu, ept_slot);
            if (!run_guard.acquired)
                return hv_status::busy;
            // A previous round's per-pCPU staging is not evidence for this
            // entry, including when hardware entry returns before capture.
            if (cpu.nested.l2_active)
                g_l2_sync[static_cast<size_t>(cpu.pcpu_id)].has_captured = false;
            if (ept_slot && (__atomic_load_n(&ept_slot->state, __ATOMIC_ACQUIRE) != ept_space_slot::kStateActive ||
                             !ept_slot->ept_obj().ready()))
                return hv_status::invalid_state;
            const auto sw_st = ensure_current_vmcs_on_pcpu(cpu, *slot, true);
            if (sw_st != hv_status::ok)
                return sw_st;
            if (!cpu.nested.l2_active && cpu.has_pending_event &&
                !write_event_to_vmcs(sess.owner, cpu.pending_event))
                return hv_status::hw_fault;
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
            if (use_msr) {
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
            uint64_t qual = 0;
            uint64_t insn_len = 0;
            uint64_t insn_info = 0;
            uint64_t guest_linear = 0;
            uint64_t guest_phys = 0;
            uint64_t exit_intr_info = 0;
            uint64_t exit_intr_err = 0;
            uint64_t idt_vec_info = 0;
            uint64_t idt_vec_err = 0;
            uint32_t valid_fields = 0;
            {
                const bool entered = use_override       ? enter_override(cpu.native_ctx)
                                     : has_direct_enter ? slot->transport.enter(slot->transport.run_ctx)
                                                        : slot->transport.enter_native(cpu.native_ctx);
                if (!entered) {
                    bool dirty = false;
                    if (use_msr) {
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
                    if (!dirty)
                        out_exit.valid_fields = kHvExitValidVmentryRejected;
                    return dirty ? hv_status::host_dirty : hv_status::hw_fault;
                }
                if (!cpu.nested.l2_active)
                    cpu.has_pending_event = false;
                bool captured_guest_msr = true;
                if (use_msr) {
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

                if (!slot->transport.vmread(slot->transport.run_ctx, kVmcsExitReason, &raw_reason))
                    return hv_status::hw_fault;
                const bool vmentry_failed = (raw_reason & UINT64_C(0x80000000)) != 0u;
                if (cpu.nested.l2_active && !vmentry_failed)
                    cpu.l2_launched = true;
                if (!slot->transport.vmread(slot->transport.run_ctx, kVmcsExitQual, &qual) ||
                    !slot->transport.vmread(slot->transport.run_ctx, kVmcsExitInsnLen, &insn_len))
                    return hv_status::hw_fault;
                valid_fields |= kHvExitValidQual | kHvExitValidInsnLen;
                const bool has_insn_info =
                    slot->transport.vmread(slot->transport.run_ctx, kVmcsExitInsnInfo, &insn_info);
                if (has_insn_info)
                    valid_fields |= kHvExitValidInsnInfo;
                const bool has_guest_linear =
                    slot->transport.vmread(slot->transport.run_ctx, kVmcsExitGuestLinear, &guest_linear);
                if (has_guest_linear)
                    valid_fields |= kHvExitValidGuestLinear;
                const bool has_guest_phys =
                    slot->transport.vmread(slot->transport.run_ctx, kVmcsExitGuestPhys, &guest_phys);
                if (has_guest_phys)
                    valid_fields |= kHvExitValidGuestPhys;
                const bool has_intr_info =
                    slot->transport.vmread(slot->transport.run_ctx, kVmcsExitIntrInfo, &exit_intr_info);
                if (has_intr_info)
                    valid_fields |= kHvExitValidIntrInfo;
                const bool has_intr_err =
                    slot->transport.vmread(slot->transport.run_ctx, kVmcsExitIntrErr, &exit_intr_err);
                if (has_intr_err)
                    valid_fields |= kHvExitValidIntrErr;
                const bool has_idt_vec_info =
                    slot->transport.vmread(slot->transport.run_ctx, kVmcsIdtVecInfo, &idt_vec_info);
                if (has_idt_vec_info)
                    valid_fields |= kHvExitValidIdtVecInfo;
                const bool has_idt_vec_err =
                    slot->transport.vmread(slot->transport.run_ctx, kVmcsIdtVecErr, &idt_vec_err);
                if (has_idt_vec_err)
                    valid_fields |= kHvExitValidIdtVecErr;
                const uint32_t exit_basic_reason = static_cast<uint32_t>(raw_reason & 0xffffu);
                if (!has_insn_info &&
                    ((exit_basic_reason >= 18u && exit_basic_reason <= 27u) ||
                     exit_basic_reason == 50u || exit_basic_reason == 53u ||
                     (exit_basic_reason == 30u && (qual & 16u) != 0u))) {
                    return hv_status::hw_fault;
                }
                if (!has_guest_linear && exit_basic_reason == 30u && (qual & 16u) != 0u)
                    return hv_status::hw_fault;
                if ((exit_basic_reason == 48u || exit_basic_reason == 49u) && !has_guest_phys)
                    return hv_status::hw_fault;
                if (exit_basic_reason == 48u && (qual & (UINT64_C(1) << 7)) != 0u && !has_guest_linear)
                    return hv_status::hw_fault;
                if (cpu.nested.l2_active && !vmentry_failed) {
                    if (!has_intr_info || !has_idt_vec_info)
                        return hv_status::hw_fault;
                    if ((exit_intr_info & (UINT64_C(1) << 31)) != 0u &&
                        (exit_intr_info & (UINT64_C(1) << 11)) != 0u && !has_intr_err)
                        return hv_status::hw_fault;
                    if ((idt_vec_info & (UINT64_C(1) << 31)) != 0u &&
                        (idt_vec_info & (UINT64_C(1) << 11)) != 0u && !has_idt_vec_err)
                        return hv_status::hw_fault;
                }
                if (cpu.nested.l2_active && !vmentry_failed &&
                    (static_cast<uint32_t>(raw_reason & 0xffffu) == 48u ||
                     static_cast<uint32_t>(raw_reason & 0xffffu) == 49u)) {
                    if (auto *e02 = l2_ept02_find(cpu)) {
                        if (auto *eslot = find_active_ept_slot_by_root(cpu.eptp)) {
                            uint8_t access = static_cast<uint8_t>(qual & 7u);
                            if (access == 0u)
                                access = 1u;
                            l0_ept_resolve_ctx rctx{eslot};
                            const uint64_t page_gpa = guest_phys & ~UINT64_C(4095);
                            const auto wres =
                                nested_ept_walk(e02->eptp12, page_gpa, access, l0_ept_resolve, &rctx);
                            if (wres.status == NESTED_EPT_OK) {
                                const auto fres =
                                    nested_ept_sparse_fill(&e02->tree, page_gpa, &wres);
                                if (fres == NESTED_SPARSE_OK || fres == NESTED_SPARSE_EXISTS) {
                                    (void)l2_ept_flush(&cpu, e02->tree.eptp);
                                    out_exit = {};
                                    out_exit.reason = exit_reason::none;
                                    out_exit.guest_phys = guest_phys;
                                    out_exit.valid_fields = kHvExitValidGuestPhys;
                                    return hv_status::ok;
                                }
                            }
                        }
                    }
                }
                if (!cpu.nested.l2_active) {
                    sync_gprs_from_native(cpu.gprs, cpu.native_gpr);
                    bool fresh_progress = false;
                    const bool snapped = snapshot_live_vmcs(*slot, cpu, false, &fresh_progress);
                    // Only the normal native entry contract saves the current
                    // accumulator into native_gpr, and a weak VMCS snapshot
                    // succeeding alone is not proof that RIP was read.
                    if (!vmentry_failed && exit_basic_reason == 30u && (qual & 16u) == 0u &&
                        has_native_enter && !has_direct_enter && !use_override && cpu.native_gpr &&
                        snapped && fresh_progress)
                        valid_fields |= kHvExitValidScalarPioRegs;
                } else if (cpu.pcpu_id >= 0 && static_cast<size_t>(cpu.pcpu_id) < kMaxPcpus) {
                    auto &l2s = g_l2_sync[static_cast<size_t>(cpu.pcpu_id)];
                    if (vmentry_failed) {
                        l2s.has_captured = false;
                    } else {
                    l2s.captured_gprs = cpu.gprs;
                    sync_gprs_from_native(l2s.captured_gprs, cpu.native_gpr);
                    l2s.captured_sregs = l2s.cfg.sregs;
                    uint64_t v = 0u;
                    bool cap_ok = true;
                    auto rd_u64 = [&](uint32_t fld, uint64_t &dst) noexcept {
                        if (!vmcs_read_u64(*slot, fld, v)) { cap_ok = false; return; }
                        dst = v;
                    };
                    rd_u64(kVmcsGuestRip, l2s.captured_gprs.rip);
                    rd_u64(kVmcsGuestRsp, l2s.captured_gprs.rsp);
                    rd_u64(kVmcsGuestRflags, l2s.captured_gprs.rflags);
                    rd_u64(kVmcsGuestCr0, l2s.captured_sregs.cr0);
                    rd_u64(kVmcsGuestCr3, l2s.captured_sregs.cr3);
                    rd_u64(kVmcsGuestCr4, l2s.captured_sregs.cr4);
                    rd_u64(kVmcsGuestEfer, l2s.captured_sregs.efer);
                    rd_u64(kVmcsGuestDr7, l2s.captured_sregs.dr7);
                    rd_u64(kVmcsGuestGdtrBase, l2s.captured_sregs.gdt_base);
                    if (vmcs_read_u64(*slot, kVmcsGuestGdtrLimit, v))
                        l2s.captured_sregs.gdt_limit = static_cast<uint16_t>(v);
                    else
                        cap_ok = false;
                    rd_u64(kVmcsGuestIdtrBase, l2s.captured_sregs.idt_base);
                    if (vmcs_read_u64(*slot, kVmcsGuestIdtrLimit, v))
                        l2s.captured_sregs.idt_limit = static_cast<uint16_t>(v);
                    else
                        cap_ok = false;
                    if (vmcs_read_u64(*slot, kVmcsGuestSysenterCs, v))
                        l2s.captured_sregs.sysenter_cs = static_cast<uint32_t>(v);
                    else
                        cap_ok = false;
                    rd_u64(kVmcsGuestSysenterEsp, l2s.captured_sregs.sysenter_esp);
                    rd_u64(kVmcsGuestSysenterEip, l2s.captured_sregs.sysenter_eip);
                    cap_ok &= read_seg_from_vmcs(*slot, kVmcsGuestEsSel, kVmcsGuestEsBase, kVmcsGuestEsLimit,
                                                 kVmcsGuestEsAr, l2s.captured_sregs.es, true);
                    cap_ok &= read_seg_from_vmcs(*slot, kVmcsGuestCsSel, kVmcsGuestCsBase, kVmcsGuestCsLimit,
                                                 kVmcsGuestCsAr, l2s.captured_sregs.cs, true);
                    cap_ok &= read_seg_from_vmcs(*slot, kVmcsGuestSsSel, kVmcsGuestSsBase, kVmcsGuestSsLimit,
                                                 kVmcsGuestSsAr, l2s.captured_sregs.ss, true);
                    cap_ok &= read_seg_from_vmcs(*slot, kVmcsGuestDsSel, kVmcsGuestDsBase, kVmcsGuestDsLimit,
                                                 kVmcsGuestDsAr, l2s.captured_sregs.ds, true);
                    cap_ok &= read_seg_from_vmcs(*slot, kVmcsGuestFsSel, kVmcsGuestFsBase, kVmcsGuestFsLimit,
                                                 kVmcsGuestFsAr, l2s.captured_sregs.fs, true);
                    cap_ok &= read_seg_from_vmcs(*slot, kVmcsGuestGsSel, kVmcsGuestGsBase, kVmcsGuestGsLimit,
                                                 kVmcsGuestGsAr, l2s.captured_sregs.gs, true);
                    cap_ok &= read_seg_from_vmcs(*slot, kVmcsGuestLdtrSel, kVmcsGuestLdtrBase, kVmcsGuestLdtrLimit,
                                                 kVmcsGuestLdtrAr, l2s.captured_sregs.ldtr, true);
                    cap_ok &= read_seg_from_vmcs(*slot, kVmcsGuestTrSel, kVmcsGuestTrBase, kVmcsGuestTrLimit,
                                                 kVmcsGuestTrAr, l2s.captured_sregs.tr, true);
                    if (vmcs_read_u64(*slot, kVmcsGuestActivityState, v))
                        l2s.captured_activity = static_cast<uint32_t>(v);
                    else
                        cap_ok = false;
                    if (vmcs_read_u64(*slot, kVmcsGuestInterruptibility, v))
                        l2s.captured_interruptibility = static_cast<uint32_t>(v);
                    else
                        cap_ok = false;
                    l2s.captured_cpu = &cpu;
                    l2s.captured_vmcs02 = cpu.nested.l2_exec_vmcs_pa;
                    l2s.has_captured = cap_ok;
                    }
                }
            }

            out_exit.reason = to_exit_reason(raw_reason);
            out_exit.qual = qual;
            out_exit.insn_len = static_cast<uint32_t>(insn_len);
            out_exit.insn_info = static_cast<uint32_t>(insn_info);
            out_exit.guest_linear = guest_linear;
            out_exit.guest_phys = guest_phys;
            out_exit.raw_reason = static_cast<uint32_t>(raw_reason);
            out_exit.exit_intr_info = static_cast<uint32_t>(exit_intr_info);
            out_exit.exit_intr_err = static_cast<uint32_t>(exit_intr_err);
            out_exit.idt_vec_info = static_cast<uint32_t>(idt_vec_info);
            out_exit.idt_vec_err = static_cast<uint32_t>(idt_vec_err);
            out_exit.valid_fields = valid_fields;
            if (!cpu.nested.l2_active)
                out_exit.translated_data_kind = translated_ept_data(out_exit);
            return hv_status::ok;
        }

    }  // namespace vmx

    namespace {
        template <typename Source>
        void populate_l2_vmcs_controls(const Source &source, hv_nested_l2_config &cfg) noexcept {
            uint64_t val = 0u;
            if (source.peek(source.context, 0x4000u, val)) {
                cfg.pin_controls = static_cast<uint32_t>(val);
                cfg.has_controls = true;
            }
            if (source.peek(source.context, 0x4002u, val)) {
                cfg.proc_controls = static_cast<uint32_t>(val);
                cfg.has_controls = true;
            }
            if (source.peek(source.context, 0x401eu, val)) {
                cfg.proc_controls2 = static_cast<uint32_t>(val);
                cfg.has_controls = true;
            }
            if (source.peek(source.context, 0x400cu, val)) {
                cfg.exit_controls = static_cast<uint32_t>(val);
                cfg.has_controls = true;
            }
            if (source.peek(source.context, 0x4012u, val)) {
                cfg.entry_controls = static_cast<uint32_t>(val);
                cfg.has_controls = true;
            }
            if (source.peek(source.context, 0x4004u, val))
                cfg.exception_bitmap = static_cast<uint32_t>(val);
            if (source.peek(source.context, 0x6000u, val))
                cfg.cr0_mask = val;
            if (source.peek(source.context, 0x6002u, val))
                cfg.cr4_mask = val;
            if (source.peek(source.context, 0x6004u, val))
                cfg.cr0_read_shadow = val;
            else
                cfg.cr0_read_shadow = cfg.sregs.cr0;
            if (source.peek(source.context, 0x6006u, val))
                cfg.cr4_read_shadow = val;
            else
                cfg.cr4_read_shadow = cfg.sregs.cr4;
            if (source.peek(source.context, 0x201au, val) && val != 0u) {
                cfg.eptp = val;
                cfg.has_eptp = true;
            }
        }

    }  // namespace

    hv_status hvcpu::prepare_nested_entry(uint64_t l2_exec_pa, const hv_gprs &gprs, const hv_sregs &sregs,
                                           const nested_entry_source &source,
                                           const nested_entry_clock &clock) noexcept {
        hv_nested_l2_config cfg{};
        cfg.gprs = gprs;
        cfg.sregs = sregs;
        uint64_t val = 0u;
        if (source.peek(source.context, 0x681eu, val)) cfg.gprs.rip = val;
        if (source.peek(source.context, 0x681cu, val)) cfg.gprs.rsp = val;
        if (source.peek(source.context, 0x6820u, val) && val != 0u) cfg.gprs.rflags = val | 0x2u;
        if (source.peek(source.context, 0x6800u, val) && val != 0u) cfg.sregs.cr0 = val;
        if (source.peek(source.context, 0x6802u, val) && val != 0u) cfg.sregs.cr3 = val;
        if (source.peek(source.context, 0x6804u, val) && val != 0u) cfg.sregs.cr4 = val;
        if (source.peek(source.context, 0x2806u, val)) cfg.sregs.efer = val;
        if (source.peek(source.context, 0x681au, val)) cfg.sregs.dr7 = val;
        if (source.peek(source.context, 0x482au, val)) cfg.sregs.sysenter_cs = static_cast<uint32_t>(val);
        if (source.peek(source.context, 0x6824u, val)) cfg.sregs.sysenter_esp = val;
        if (source.peek(source.context, 0x6826u, val)) cfg.sregs.sysenter_eip = val;
        auto load_seg = [&](hv_seg &seg, uint32_t sel, uint32_t lim, uint32_t ar, uint32_t base) noexcept {
            if (source.peek(source.context, sel, val)) seg.selector = static_cast<uint16_t>(val);
            if (source.peek(source.context, lim, val)) seg.limit = static_cast<uint32_t>(val);
            if (source.peek(source.context, ar, val) && val != 0u) seg.attr = static_cast<uint32_t>(val);
            if (source.peek(source.context, base, val)) seg.base = val;
        };
        load_seg(cfg.sregs.es, 0x0800u, 0x4800u, 0x4814u, 0x6806u);
        load_seg(cfg.sregs.cs, 0x0802u, 0x4802u, 0x4816u, 0x6808u);
        load_seg(cfg.sregs.ss, 0x0804u, 0x4804u, 0x4818u, 0x680au);
        load_seg(cfg.sregs.ds, 0x0806u, 0x4806u, 0x481au, 0x680cu);
        load_seg(cfg.sregs.fs, 0x0808u, 0x4808u, 0x481cu, 0x680eu);
        load_seg(cfg.sregs.gs, 0x080au, 0x480au, 0x481eu, 0x6810u);
        load_seg(cfg.sregs.ldtr, 0x080cu, 0x480cu, 0x4820u, 0x6812u);
        load_seg(cfg.sregs.tr, 0x080eu, 0x480eu, 0x4822u, 0x6814u);
        if (source.peek(source.context, 0x6816u, val)) cfg.sregs.gdt_base = val;
        if (source.peek(source.context, 0x4810u, val)) cfg.sregs.gdt_limit = static_cast<uint16_t>(val);
        if (source.peek(source.context, 0x6818u, val)) cfg.sregs.idt_base = val;
        if (source.peek(source.context, 0x4812u, val)) cfg.sregs.idt_limit = static_cast<uint16_t>(val);
        populate_l2_vmcs_controls(source, cfg);
        if (source.peek(source.context, 0x4826u, val)) cfg.activity_state = static_cast<uint32_t>(val);
        if (source.peek(source.context, 0x4824u, val)) cfg.interruptibility = static_cast<uint32_t>(val);
        if (source.peek(source.context, 0x4016u, val) && (val & (UINT64_C(1) << 31)) != 0u) {
            cfg.entry_intr_info = static_cast<uint32_t>(val);
            if (source.peek(source.context, 0x4018u, val)) cfg.entry_err_code = static_cast<uint32_t>(val);
            if (source.peek(source.context, 0x401au, val)) cfg.entry_insn_len = static_cast<uint32_t>(val);
            cfg.has_entry_intr = true;
        }
        clock.armed = false;
        clock.deadline = 0u;
        if (clock.enabled && clock.read && clock.remaining && (cfg.pin_controls & (UINT32_C(1) << 6)) != 0u) {
            uint64_t l1_timer = 0u;
            (void)source.peek(source.context, 0x482eu, l1_timer);
            const uint64_t now_tsc = clock.read();
            const uint64_t delta_tsc = (l1_timer & UINT64_C(0xffffffff)) << clock.shift;
            clock.armed = true;
            clock.deadline = (delta_tsc > UINT64_MAX - now_tsc) ? UINT64_MAX : (now_tsc + delta_tsc);
            uint64_t ticks = 0u;
            if (clock.remaining(clock.extended, true, clock.deadline, now_tsc, ticks)) {
                cfg.preempt_timer = static_cast<uint32_t>(ticks);
                cfg.has_preempt_timer = true;
            }
        }

        const uint64_t l1_gpa = source.current_gpa(source.context);
        const auto sync = sync_nested_l2_vmcs_config(l2_exec_pa, cfg);
        return sync == hv_status::ok ? enter_nested_l2(l1_gpa, l2_exec_pa, false, 0u) : sync;
    }

    hv_status hvcpu::resume_timed_nested_entry(uint64_t l2_exec_pa, const hv_gprs &gprs, const hv_sregs &sregs,
                                                uint32_t activity, uint32_t interruptibility, uint64_t ticks,
                                                const nested_entry_source &source) noexcept {
        hv_nested_l2_config cfg{};
        cfg.gprs = gprs;
        cfg.sregs = sregs;
        cfg.activity_state = activity;
        cfg.interruptibility = interruptibility;
        populate_l2_vmcs_controls(source, cfg);
        cfg.preempt_timer = static_cast<uint32_t>(ticks);
        cfg.has_preempt_timer = true;
        const uint64_t l1_gpa = source.current_gpa(source.context);
        const auto drain = drain_nested_l2();
        if (drain != hv_status::ok)
            return drain;
        const auto sync = sync_nested_l2_vmcs_config(l2_exec_pa, cfg);
        return sync == hv_status::ok ? enter_nested_l2(l1_gpa, l2_exec_pa, false, 0u) : sync;
    }

}  // namespace syle

extern "C" bool syle_vmx_backend_owns_vmcs_page(uint64_t vmcs_pa) {
    return syle::vmx::backend::owns_vmcs_page(vmcs_pa);
}
