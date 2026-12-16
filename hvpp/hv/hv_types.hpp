#ifndef SYLE_HV_TYPES_HPP
#define SYLE_HV_TYPES_HPP

#include <cstddef>
#include <cstdint>

#define SYLE_HV_EQUARANTINED 8

enum hv_instance_phase {
    HV_INSTANCE_EMPTY,
    HV_INSTANCE_DISABLED,
    HV_INSTANCE_ENABLED,
    HV_INSTANCE_DRAINING
};

struct hv_instance_resources {
    int (*acquire)(void *context);
    int (*release)(void *context);
};

struct hv_instance_service {
    int (*drain)(void *context);
};

namespace syle {
    inline constexpr size_t kHvMaxPcpus = 128u;


    enum class hv_status : int32_t {
        ok = 0,
        unsupported,
        invalid_arg,
        invalid_state,
        no_memory,
        busy,
        not_bound,
        hw_fault,
        host_dirty,
    };

    enum class hv_vendor : uint8_t {
        unknown = 0,
        intel_vmx = 1,
        amd_svm = 2,
    };

    /* Detect CPU hardware virtualization vendor from CPUID leaves (x86-64). */
    inline hv_vendor detect_host_vendor() noexcept {
#if defined(__x86_64__) || defined(__i386__)
        uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
        __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0u), "c"(0u));
        const bool is_intel = (ebx == 0x756e6547u && edx == 0x49656e69u && ecx == 0x6c65746eu);
        const bool is_amd = (ebx == 0x68747541u && edx == 0x69746e65u && ecx == 0x444d4163u);
        if (is_intel) {
            __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1u), "c"(0u));
            return (ecx & (1u << 5)) ? hv_vendor::intel_vmx : hv_vendor::unknown;
        }
        if (is_amd) {
            __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000001u), "c"(0u));
            return (ecx & (1u << 2)) ? hv_vendor::amd_svm : hv_vendor::unknown;
        }
#endif
        return hv_vendor::unknown;
    }

    /* Detect CPU physical address width from CPUID leaf 0x80000008 (x86-64). */
    inline uint8_t detect_phys_addr_bits() noexcept {
#if defined(__x86_64__) || defined(__i386__)
        uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
        __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000u), "c"(0u));
        if (eax >= 0x80000008u) {
            __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000008u), "c"(0u));
            const uint8_t bits = static_cast<uint8_t>(eax & 0xffu);
            if (bits >= 36u && bits <= 52u)
                return bits;
        }
#endif
        return 48u;
    }

    /* Physical page allocator hook supplied by host/krnl for VMCS/VMCB/Stage-2 tables. */
    struct page_allocator_ops {
            void *ctx{};
            bool (*alloc_page)(void *ctx, uint64_t &out_hpa, void *&out_va) noexcept {};
            void (*free_page)(void *ctx, uint64_t hpa, void *va) noexcept {};
            bool (*try_free_page)(void *ctx, uint64_t hpa, void *va) noexcept {};
    };

    /* Host reference clock / TSC calibration hook. */
    struct clock_ops {
            void *ctx{};
            uint64_t (*now_ns)(void *ctx) noexcept {};
            uint64_t (*tsc_khz)(void *ctx) noexcept {};
    };

    enum class smp_call_status : uint8_t {
        ok = 0,
        unsupported,            // Definitely not executed (missing SMP hook / unsupported)
        offline,                // Definitely not executed (target pCPU offline or invalid)
        busy,                   // Definitely not executed (target busy / rejected before dispatch)
        timed_out_unconfirmed,  // Possibly executed or still in flight (NOT cancelled; do not free/reuse)
        failed,                 // Executed and returned failure, or aborted after dispatch
    };

    /* Host SMP identity and cross-CPU dispatch/notification hook (does not own vCPUs). */
    struct smp_ops {
            void *ctx{};
            uint32_t (*current_pcpu)(void *ctx) noexcept {};
            uint32_t (*pcpu_count)(void *ctx) noexcept {};
            bool (*broadcast_invept)(void *ctx, uint16_t space_id, uint64_t root_token) noexcept {};
            bool (*kick_pcpu)(void *ctx, uint32_t pcpu_id) noexcept {};
            smp_call_status (*call_on_pcpu)(void *ctx, uint32_t pcpu_id, bool (*fn)(void *fn_ctx) noexcept,
                                            void *fn_ctx, uint64_t call_token) noexcept {};
            bool (*is_call_retired)(void *ctx, uint32_t pcpu_id, uint64_t call_token) noexcept {};
    };

    /* Hardware DMA isolation hook for Intel VT-d / AMD-Vi IOMMU backends. */
    struct iommu_ops {
            void *ctx{};
            bool (*map_dma)(void *ctx, uint16_t bdf, uint64_t gpa, uint64_t hpa, uint64_t size,
                            unsigned perms) noexcept {};
            bool (*unmap_dma)(void *ctx, uint16_t bdf, uint64_t gpa, uint64_t size) noexcept {};
            bool (*flush_iotlb)(void *ctx, uint16_t bdf) noexcept {};

            [[nodiscard]] constexpr bool valid() const noexcept {
                return map_dma != nullptr && unmap_dma != nullptr && flush_iotlb != nullptr;
            }
    };

    /* Hardware host-IRQ routing primitive for device assignment. */
    struct host_irq_ops {
            void *ctx{};
            bool (*bind_irq)(void *ctx, uint16_t bdf, uint32_t host_irq) noexcept {};
            bool (*unbind_irq)(void *ctx, uint16_t bdf, uint32_t host_irq) noexcept {};
            bool (*service_irq)(void *ctx, uint16_t bdf, uint32_t host_irq) noexcept {};
    };

    /* Physical PCI configuration space access hook supplied by host/krnl. */
    struct pci_cfg_ops {
            void *ctx{};
            uint32_t (*read32)(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) noexcept {};
            void (*write32)(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t value) noexcept {};
            void (*write16)(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint16_t value) noexcept {};
    };

    /* External Stage-2 page-table backing callbacks for managed platform memory. */
    struct stage2_table_ops {
            void *ctx{};
            uint64_t (*allocate)(void *ctx, unsigned level, uint64_t hint) noexcept {};
            uint64_t *(*map)(void *ctx, uint64_t pa) noexcept {};
            bool (*owns)(void *ctx, uint64_t pa) noexcept {};
    };

    /* External Stage-2 quiescent/invalidation/release lifecycle hooks. */
    struct stage2_control_ops {
            void *ctx{};
            bool (*quiescent)(void *ctx) noexcept {};
            bool (*invalidate)(void *ctx, uint64_t root_token) noexcept {};
            bool (*detached)(void *ctx) noexcept {};
            bool (*release_tables)(void *ctx) noexcept {};
    };

    /* Consolidated host/platform primitive table stored by value inside hv (zero dangling ops pointers). */
    struct host_ops {
            page_allocator_ops pages{};
            clock_ops clock{};
            smp_ops smp{};
            iommu_ops iommu{};
            pci_cfg_ops pci_cfg{};
    };

    /* Read-only physical CPU virtualization capability snapshot. */
    struct hv_caps {
            hv_vendor vendor{hv_vendor::unknown};
            uint32_t max_pcpus{};
            uint8_t phys_addr_bits{48};
            bool has_ept_npt{};
            bool has_vpid_asid{};
            bool has_unrestricted_guest{};
            bool has_apicv_avic{};
            bool has_nested{};
            bool has_iommu{};
    };

    enum class mem_cache_type : uint8_t {
        wb = 0,
        uc = 1,
        wc = 2,
        wt = 3,
    };

    struct mem_perm {
            uint8_t r : 1 {};
            uint8_t w : 1 {};
            uint8_t x : 1 {};
            mem_cache_type cache{mem_cache_type::wb};
    };

    struct hv_gprs {
            uint64_t rax{}, rbx{}, rcx{}, rdx{}, rsi{}, rdi{}, rbp{}, rsp{};
            uint64_t r8{}, r9{}, r10{}, r11{}, r12{}, r13{}, r14{}, r15{};
            uint64_t rip{}, rflags{};
    };

    struct hv_seg {
            uint64_t base{};
            uint32_t limit{};
            uint16_t selector{};
            uint16_t attr{};
    };

    struct hv_sregs {
            hv_seg cs{}, ds{}, es{}, fs{}, gs{}, ss{}, tr{}, ldtr{};
            uint64_t gdt_base{}, idt_base{};
            uint16_t gdt_limit{}, idt_limit{};
            uint64_t cr0{}, cr2{}, cr3{}, cr4{}, cr8{}, efer{};
            uint64_t dr7{}, sysenter_cs{}, sysenter_esp{}, sysenter_eip{};
    };

    struct hv_cpu_controls {
            bool intercept_io{};
            bool intercept_hlt{};
            bool intercept_cpuid{};
            bool intercept_msr{};
            bool intercept_cr3{};
            bool enable_apicv{};
            bool enable_nested{};
    };

    enum class event_type : uint8_t {
        ext_irq = 0,
        nmi = 1,
        hw_exception = 2,
        sw_interrupt = 3,
    };

    struct hv_event {
            event_type type{event_type::ext_irq};
            uint8_t vector{};
            bool has_error_code{};
            uint32_t error_code{};
            uint32_t insn_len{};
    };

    enum class exit_reason : uint16_t {
        none = 0,
        io,
        mmio,
        ept_npt_violation,
        cpuid,
        msr_read,
        msr_write,
        cr_access,
        hlt,
        ext_irq,
        irq_window,
        nmi_window,
        exception,
        triple_fault,
        nested,
        unknown,
        memory_breakpoint,
    };

    inline constexpr uint32_t kHvExitValidQual = 1u << 0;
    inline constexpr uint32_t kHvExitValidInsnLen = 1u << 1;
    inline constexpr uint32_t kHvExitValidInsnInfo = 1u << 2;
    inline constexpr uint32_t kHvExitValidGuestLinear = 1u << 3;
    inline constexpr uint32_t kHvExitValidGuestPhys = 1u << 4;
    inline constexpr uint32_t kHvExitValidIntrInfo = 1u << 5;
    inline constexpr uint32_t kHvExitValidIntrErr = 1u << 6;
    inline constexpr uint32_t kHvExitValidIdtVecInfo = 1u << 7;
    inline constexpr uint32_t kHvExitValidIdtVecErr = 1u << 8;
    inline constexpr uint32_t kHvExitValidVmentryRejected = 1u << 9;
    // Backend evidence for this ordinary scalar I/O exit, not a cached register read.
    inline constexpr uint32_t kHvExitValidScalarPioRegs = 1u << 10;

    /* A ticket identifies a CPU lifetime and a single instruction. Never key
     * completion by a reusable vCPU index or by the device address. */
    struct hv_io_id {
            uint64_t cpu{};
            uint64_t sequence{};
            bool operator==(const hv_io_id &) const noexcept = default;
    };

    enum class hv_io_kind : uint8_t { none, pio };
    enum class hv_io_outcome : uint8_t { fault, rejected, ok };

    struct hv_io_reply {
            hv_io_outcome outcome{hv_io_outcome::fault};
            uint64_t value{};
    };

    // Scalar PIO only. String I/O and MMIO keep the existing exit path.
    struct hv_io_request {
            hv_io_id id{};
            hv_io_kind kind{};
            bool write{};
            uint8_t width{};
            uint16_t port{};
            // Original accumulator for the existing PIO callback contract.
            // Width describes the device transfer, not the register size.
            uint64_t value{};
    };

    // Address evidence from a platform exit, not a decoded instruction,
    // aperture lease, or permission to access a device.
    enum class hv_translated_data_kind : uint8_t { none, read, write };

    struct hv_translated_data {
            hv_translated_data_kind kind{};
            uint64_t guest_linear{};
            uint64_t guest_phys{};
    };

    // Ordinary final data access to an HVM-owned, unmapped GPA range.
    struct hv_memory_breakpoint_hit {
            uint64_t id{}, guest_phys{};
            hv_translated_data_kind access{};
    };

    struct hv_exit {
            exit_reason reason{exit_reason::none};
            uint32_t insn_len{};
            uint64_t qual{};
            uint64_t guest_linear{};
            uint64_t guest_phys{};
            uint32_t raw_reason{};
            uint32_t insn_info{};
            uint32_t exit_intr_info{};
            uint32_t exit_intr_err{};
            uint32_t idt_vec_info{};
            uint32_t idt_vec_err{};
            uint32_t valid_fields{};
            hv_translated_data_kind translated_data_kind{};
            hv_io_request io{};
            hv_memory_breakpoint_hit memory_breakpoint{};

            // The addresses are for the observed access at exit, not
            // necessarily the start and full span of a Guest operand.
            [[nodiscard]] constexpr hv_translated_data translated_data() const noexcept {
                if (translated_data_kind == hv_translated_data_kind::none)
                    return {};
                return {translated_data_kind, guest_linear, guest_phys};
            }
    };

    struct hv_nested_l2_config {
            hv_gprs gprs{};
            hv_sregs sregs{};
            uint64_t cr0_mask{};
            uint64_t cr4_mask{};
            uint64_t cr0_read_shadow{};
            uint64_t cr4_read_shadow{};
            uint64_t eptp{};
            uint32_t pin_controls{};
            uint32_t proc_controls{};
            uint32_t proc_controls2{};
            uint32_t exit_controls{};
            uint32_t entry_controls{};
            uint32_t exception_bitmap{};
            uint32_t activity_state{};
            uint32_t interruptibility{};
            uint32_t entry_intr_info{};
            uint32_t entry_err_code{};
            uint32_t entry_insn_len{};
            uint32_t preempt_timer{};
            bool has_controls{};
            bool has_eptp{};
            bool has_entry_intr{};
            bool has_preempt_timer{};
    };

    struct pci_bdf {
            uint16_t segment{};
            uint8_t bus{};
            uint8_t dev{};
            uint8_t fn{};

            [[nodiscard]] constexpr uint16_t packed() const noexcept {
                return static_cast<uint16_t>((static_cast<uint16_t>(bus) << 8) |
                                             (static_cast<uint16_t>(dev & 0x1fu) << 3) |
                                             static_cast<uint16_t>(fn & 0x7u));
            }
    };

    struct pci_bar_info {
            uint64_t hpa{};
            uint64_t size{};
            bool is_mmio{};
            bool is_64bit{};
            bool prefetchable{};
    };

    inline constexpr uint32_t kHvXstateLayoutV1 = 1u;
    inline constexpr uint64_t kHvXstateCapXcr0 = 1ull << 0;
    inline constexpr uint64_t kHvXstateCapXss = 1ull << 1;
    inline constexpr uint64_t kHvXstateCapFxsave = 1ull << 2;
    inline constexpr uint64_t kHvXstateCapAll = kHvXstateCapXcr0 | kHvXstateCapXss | kHvXstateCapFxsave;
    inline constexpr size_t kHvXstateFxsaveBytes = 512u;
    inline constexpr uint64_t kHvXstateLegacyBvMask = 3ull;
    inline constexpr size_t kHvMaxMsrSwapEntries = 16u;

    struct hv_xstate {
            uint32_t layout_version{kHvXstateLayoutV1};
            uint32_t reserved{};
            uint64_t supported_mask{};
            uint64_t xcr0{1u};
            uint64_t xss{};
            uint64_t xstate_bv{kHvXstateLegacyBvMask};
            alignas(16) uint8_t fxsave[kHvXstateFxsaveBytes]{};
    };

    struct hv_msr_swap_entry {
            uint32_t index{};
            uint32_t reserved{};
            uint64_t value{};
    };

    /* Explicit Nested VMCS boundary state: separates L1 logical virtual VMCS identity,
     * optional hardware VMCS shadowing (acceleration only), and L0 active L2 execution VMCS. */
    struct hv_nested_state {
            uint64_t l1_virtual_vmcs_gpa{};
            uint64_t l2_exec_vmcs_pa{};
            uint64_t shadow_vmcs_pa{};
            bool l2_active{};
            bool shadowing_enabled{};
    };

}  // namespace syle

#endif /* SYLE_HV_TYPES_HPP */
