#ifndef SYLE_HVPP_MACH_HOST_RUNTIME_HPP
#define SYLE_HVPP_MACH_HOST_RUNTIME_HPP

#include <cstddef>
#include <cstdint>

#include "../vmm.hpp"

struct syle_runtime_profile;

struct syle_framebuffer;

namespace syle::mach {
    enum class stor : uint8_t { virtio, nvme };
    enum class acpi : uint8_t { min, full };

    struct uconf {
        acpi acpi_mode{acpi::min};
        stor stor_mode{stor::virtio};
        uint32_t vcpus{1};
        uint64_t ram_sz{0};
        uint64_t gen{0};
        bool nested{false};
        bool pt{false};
        bool warm_rst{false};
        bool msr_bmp{false};
        bool high_ram{false};
        bool tsc_sync{false};
        bool s5_menu{false};

        constexpr bool valid() const noexcept {
            return vcpus && vcpus <= 128 &&
                   (acpi_mode == acpi::min || acpi_mode == acpi::full) &&
                   (stor_mode == stor::virtio || stor_mode == stor::nvme);
        }
    };

    [[nodiscard]] bool install(const syle_runtime_profile &profile) noexcept;
#ifdef SYLE_KERNEL
    [[nodiscard]] bool bind_firmware_disk(const void *p, size_t n) noexcept;
    [[nodiscard]] bool bind_firmware_display(const ::syle_framebuffer *f) noexcept;
    void probe_early_storage() noexcept;
#endif
}  // namespace syle::mach

namespace syle::mach::detail_rt {
    enum class step_completion : uint8_t { failure, retry_no_commit, publish, power_off };

    // The real firmware and ordinary host ABI fixture exercise this same
    // adapter; an unconfirmed AP may not publish or be retried as a no-op.
    [[nodiscard]] constexpr step_completion classify_step_completion(bool confirmed, exit_act action) noexcept {
        if (!confirmed)
            return step_completion::failure;
        switch (action) {
            case exit_act::retry: return step_completion::retry_no_commit;
            case exit_act::cont:
            case exit_act::halt: return step_completion::publish;
            case exit_act::stop: return step_completion::power_off;
            default: return step_completion::failure;
        }
    }
}

#ifdef SYLE_KERNEL
#ifdef SYLE_PERF
#include "host_perf.hpp"
#endif
#include "../vm/devices/pc_firmware.hpp"
#include "../vm/devices/acpi_tables.h"
#include "../vm/devices/firmware_fwcfg.h"
#include "../vm/devices/fw_devs.hpp"
#include "../vm/devices/pt_device.hpp"
#include "../vm/devices/uart/model.h"
#include "../vm/vmem/guest_access.hpp"
#include "../../include/krnl/cpu.hpp"
#include "../../include/krnl/mem.hpp"
#include "../../include/krnl/dev.hpp"
#include "../../include/krnl/diag.hpp"
#include "../../include/syle/boot.h"
#include "../../include/syle/host_block.h"
#include "../../include/syle/host_console.h"
#include "../../include/syle/host_cpu.h"
#include "../../include/syle/host_log.h"
#include "../../krnl/devices/pci/function.hpp"
#include "../../krnl/devices/pci/diagnostics.hpp"
#include "../vm/devices/virtio_blk/transport.h"

namespace syle::mach::detail_rt {

    constexpr uint64_t kLowRamLimitBytes = UINT64_C(0x40000000);
#ifdef SYLE_GUEST_MEMORY_MIB
    constexpr uint64_t kGuestMemoryMib = static_cast<uint64_t>(SYLE_GUEST_MEMORY_MIB);
#else
    // Reserve metadata for the largest Linux profile. Allocate only the
    // selected RAM size at CREATE.
    constexpr uint64_t kGuestMemoryMib = UINT64_C(192);
#endif
    constexpr uint64_t kDefaultGuestRamBytes = kGuestMemoryMib * UINT64_C(1024) * UINT64_C(1024);
    constexpr size_t kMaxGuestPages = static_cast<size_t>(kGuestMemoryMib * 256u) + 2048u;
    constexpr size_t kMaxEptPages = static_cast<size_t>(kGuestMemoryMib / 2u) + 512u;
    constexpr uint32_t kMaxRuntimeVcpus = SYLE_GUEST_MAX_VCPUS;
    static_assert(kMaxRuntimeVcpus == SYLE_MAX_CPUS && kMaxRuntimeVcpus == syle::domain::kMaxCpus,
                  "kMaxRuntimeVcpus must match SYLE_MAX_CPUS and domain::kMaxCpus");
    inline constexpr unsigned kMachineCount = 3;
#ifdef SYLE_PERF
    // Keep all slots in .bss even though the primary runtime has nonzero initializers.
    alignas(64) inline constinit perf::window<kMaxRuntimeVcpus> perf_windows[kMachineCount]{};
#endif
    constexpr uint32_t kMaxHostPcpus = HOST_AP_LIMIT + 1u;

    struct umach_kernel_runtime;

    struct remote_invept_args {
        uint32_t pcpu_id{};
        uint64_t eptp{};
    };
    struct remote_step_args {
        umach_kernel_runtime *rt{};
        uint32_t vcpu_id{};
        uint32_t pcpu_id{};
        const vm::parallel_round *round{};
        uint64_t round_deadline_ns{};
        hv_exit exit{};
        exit_act result{};
        uint64_t step_dt_ns{};
    };
    struct remote_close_args {
        uint32_t pcpu_id{};
    };

    // Host-owned arguments remain resident until the CPU worker retires the call.
    struct ap_context {
        uint32_t vmx_ready{};
        uint64_t async_token{};
        uint64_t quarantined_token{};
        umach_kernel_runtime *wave_rt{};
        remote_invept_args invept_arg{};
        remote_step_args step_arg{};
        remote_close_args close_arg{};
    };

    // Per-VM PCI/VT-d passthrough slot state (owned by umach_kernel_runtime).
    struct pci_slot {
        alignas(krnl::pci::function) unsigned char storage[sizeof(krnl::pci::function)]{};
        krnl::pci::function *hardware{};
        umach_kernel_runtime *owner{};
        krnl::pci::mmio_obs observations{};
        bool assigned{};
        bool rollback_pending{};
        bool hw_quiesced{};
        uint16_t bdf{};
        pt_device pt{};
        pt_bar_routes *guest_bars{};
        volatile uint8_t *bar_host_va[6]{};
        uint32_t host_vec_base_idx{};
        uint32_t irq_count{};
    };

    // VMM-owned per-AP runtime state; physical CPU topology and workers live in krnl::cpu.
    struct host_runtime {
        ap_context aps[HOST_AP_LIMIT]{};
        uint64_t invept_failed_mask[2]{};
    };
    extern host_runtime g_host;

    // Each managed root owns its table allocations, including failed releases.
    struct stage2_pages {
        uint64_t pages[kMaxEptPages]{};
        size_t used{};
        [[nodiscard]] stage2_table_ops tables() noexcept;
        [[nodiscard]] bool release() noexcept;
    };

    struct umach_kernel_runtime {
        uint32_t index{};
        vm_slot *manager{};
        domain *root{};
        uconf config{};
        bool assembled{};
        struct guest_grant_record {
            uint64_t handle{};
            size_t map_base{};
            size_t live_pages{};
            size_t orig_pages{};
            bool in_use{};
            bool rollback{};
            bool quarantined{};
        };
        static constexpr size_t kGuestBitmapWords = (kMaxGuestPages + 63u) / 64u;
        // Keep the zero-filled page pool in .bss even when runtime fields have
        // nonzero defaults. In the 4 GiB profile this array alone exceeds the EFI file limit.
        uint64_t *guest_pages{};
        size_t page_capacity{};
        uint64_t guest_page_bitmap[kGuestBitmapWords]{};
        uint32_t guest_slot_map[kMaxGuestPages]{};
        guest_grant_record guest_grants[::vmm::quota::kMaxGrants]{};
        size_t guest_grant_count{};
        size_t guest_pages_used{};
        uint64_t guest_grant_gen{};
        static constexpr size_t kEntryCtxBytes = 256u;
        alignas(16) uint8_t entry_ctxs[kMaxRuntimeVcpus][kEntryCtxBytes]{};
        stage2_pages ept{};
        mem_grant low_grant{};
        mem_grant high_grant{};
        mem_grant fw_grant{};
        mem_grant vars_grant{};
        uint64_t fw_gpa{};
        uint64_t vars_gpa{};
        linux_uart uart{};
        linux_uart uart_staged{};
        bool uart_stage_active{};
        alignas(64) uint32_t coord_lock{};
        alignas(64) uint32_t par_stop{};
        uint64_t par_last_poll_ns{};
        uint32_t vcpu_count{};
        uint32_t hwcpu_count{};
        bool slat_held{};
        bool slat_ready{};
        bool low_mapped{};
        bool high_mapped{};
        bool fw_mapped{};
        bool vars_mapped{};
        syle::vm_devices::plat_conf platform{};
        syle::vm_devices::pc_firmware pc_fw{};
        bool pc_fw_registered{};
        struct vrt virtio_disk{};
        uint32_t pci_cfg_addr{};
        uint32_t pci_cfg_addr_staged{};
        bool pci_cfg_addr_stage_active{};
        bool virtio_disk_registered{};
        bool virtio_pio_mapped{};
        uint16_t virtio_pio_base{};
        bool pci_cfg_registered{};
        bool display_mmio_registered{};
        bool fw_cfg_registered{};
        uint16_t fw_cfg_selector{};
        uint64_t fw_cfg_cursor{};
        uint32_t fw_cfg_dma_hi{};
        bool ramfb_active{};
        uint64_t ramfb_addr{};
        uint32_t ramfb_width{};
        uint32_t ramfb_height{};
        uint32_t ramfb_stride{};
        struct fw_cfg_stage_state {
            bool has_sel{};
            uint16_t sel{};
            bool has_cursor{};
            uint64_t cursor{};
            bool has_dma_hi{};
            uint32_t dma_hi{};
            bool has_ramfb{};
            uint64_t ramfb_addr{};
            uint32_t ramfb_width{};
            uint32_t ramfb_height{};
            uint32_t ramfb_stride{};
            bool has_dma{};
            bool dma_read{};
            uint64_t dma_desc_gpa{};
            uint64_t dma_dst_gpa{};
            uint32_t dma_len{};
            uint16_t dma_sel{};
            uint64_t dma_src_cursor{};
        };
        fw_cfg_stage_state fw_cfg_staged{};
        bool fw_cfg_stage_active{};
        bool fw_cfg_faulted{};
        bool full_pc_acpi{};
        bool fw_cfg_acpi_ready{};
        bool fw_cfg_smp_ready{};
        uint8_t fw_cfg_cpu_count_le[2]{};
        uint8_t fw_cfg_ram_size_le[8]{};
        uint32_t fw_cfg_smp_tables_size{};
        uint8_t fw_cfg_smp_dir[SYLE_ACPI_WIN_DIRECTORY_BYTES]{};
        uint8_t fw_cfg_smp_tables[FFC_ACPI_BYTES(FFC_MAX_CPUS)]{};
        uint32_t fw_cfg_acpi_tables_size{};
        uint8_t fw_cfg_acpi_tables[SYLE_ACPI_WIN_TABLES_CAPACITY]{};
        uint8_t fw_cfg_acpi_loader[SYLE_ACPI_WIN_LOADER_BYTES]{};
        uint8_t fw_cfg_acpi_dir[SYLE_ACPI_WIN_DIRECTORY_BYTES]{};
        uint64_t last_ramfb_present_ns{};
        bool uart_registered{};
        bool fw_stubs_registered{};
        bool nested_mode{};
        bool running{};
        const void *mem_provider{};
        struct host_block_binding boot_store{};
        const uint8_t *disk_bytes{};
        size_t disk_size{};
        struct syle_framebuffer framebuffer{};
        bool early_storage_probed{};
        bool disk_bound{};
        bool display_bound{};
        uint16_t pt_candidate_bdfs[::vmm::admit::kMaxGuestSlots]{};
        uint32_t pt_candidate_count{};
        pt_grant pt_grants[::vmm::admit::kMaxGuestSlots]{};
        uint32_t pt_grant_count{};
        uint16_t pt_stopped_bdfs[::vmm::admit::kMaxGuestSlots]{};
        pt_guest_state pt_stopped_states[::vmm::admit::kMaxGuestSlots]{};
        uint32_t pt_stopped_count{};
        pci_slot pci_slots[::vmm::admit::kMaxGuestSlots]{};
        alignas(4) uint32_t pt_pending_irqs{};
        bool pt_root_retry{};
        struct nested_grant_slot {
            alignas(void *) unsigned char raw[32]{};
        };
        nested_grant_slot nested_grants[kMaxRuntimeVcpus]{};
        [[nodiscard]] uint64_t vm_id() const noexcept {
            return manager ? manager->vm_id() : static_cast<uint64_t>(index) + 1u;
        }
        struct perf_counters {
            uint64_t window_start_ns{};
            uint64_t steps{};
            uint64_t step_ns{};
            uint64_t pre_ns{};
            uint64_t mmio_ns{};
            uint64_t io_ns{};
            uint64_t vrt_cfg{};
            uint64_t disk_irq_attempts{}, disk_irq_missed{}, disk_isr_acks{};
            uint16_t last_io_port{};
            uint64_t exit_io{};
            uint64_t exit_mmio{};
            uint64_t exit_cr8{};
            uint64_t exit_cpuid{};
            uint64_t exit_msr{};
            uint64_t exit_hlt{};
            uint64_t exit_preempt{};
            uint64_t exit_irq_win{};
            uint64_t exit_other{};
            uint64_t mmio_lapic{};
            uint64_t mmio_ioapic{};
            uint64_t mmio_hpet{};
            uint64_t mmio_other{};
            uint64_t virtio_notifies{};
            uint64_t virtio_ns{};
            uint64_t irq_ioapic{};
            uint64_t irq_ioapic_fail{};
            uint64_t irq_pic{};
            uint64_t irq_pic_fail{};
            uint64_t irq_last_pin{};
            uint64_t irq_last_vec{};
            uint64_t irq_last_dest{};
            uint64_t irq_last_low{};
            uint64_t irq_last_high{};
            uint64_t vcpu_steps[kMaxRuntimeVcpus]{};
        };
        perf_counters perf{};
#ifdef SYLE_PERF
        auto &timings() noexcept { return perf_windows[index]; }
#endif
        uint64_t generation{};
        uint64_t pages_baseline{};
        bool pages_baseline_valid{};
        bool pt_revoked_on_stop{};
    };

    // 宿主机内存与设备后端按 vm_id 路由至对应槽位运行时的查找表。
    struct mem_pool_table {
        umach_kernel_runtime *const *slots{};
        size_t count{};
    };

    /* ---- hvpp/mach/host_smp.cpp ---- */
    void zero_page(void *va) noexcept;
    void copy_bytes(void *dst, const void *src, size_t n) noexcept;
    uint64_t read_tsc() noexcept;
    uint64_t detect_tsc_khz() noexcept;
    uint64_t tsc_to_ns(uint64_t tsc, uint64_t khz) noexcept;
    bool krnl_hv_pcpu_active(uint32_t pcpu_id) noexcept;
    bool krnl_hv_pcpu_open(uint32_t pcpu_id) noexcept;
    bool krnl_hv_pcpu_close(uint32_t pcpu_id) noexcept;
    bool krnl_hv_pcpu_invept(uint32_t pcpu_id, uint64_t eptp) noexcept;
    bool krnl_host_alloc_page(void *, uint64_t &out_hpa, void *&out_va) noexcept;
    void krnl_host_free_page(void *, uint64_t hpa, void *) noexcept;
    bool krnl_host_try_free_page(void *, uint64_t hpa, void *) noexcept;
    uint64_t krnl_host_tsc_khz(void *) noexcept;
    uint64_t krnl_host_now_ns(void *) noexcept;
    uint32_t krnl_current_pcpu(void *) noexcept;
    uint32_t krnl_pcpu_count(void *) noexcept;
    bool krnl_broadcast_invept(void *ctx, uint16_t, uint64_t eptp) noexcept;
    bool krnl_kick_pcpu(void *ctx, uint32_t pcpu_id) noexcept;
    smp_call_status krnl_call_on_pcpu(void *ctx, uint32_t pcpu_id, bool (*fn)(void *) noexcept, void *arg,
                                      uint64_t call_token) noexcept;
    bool krnl_is_call_retired(void *ctx, uint32_t pcpu_id, uint64_t call_token) noexcept;
    exit_act krnl_step_cpu_local(umach_kernel_runtime &rt, uint32_t vcpu_id, uint32_t pcpu_id, hv_exit &exit) noexcept;
    bool krnl_clock_sample(void *, uint64_t &out_ns, uint64_t &out_epoch) noexcept;
    bool krnl_bsp_invept(uint64_t eptp) noexcept;
    bool krnl_drain_all_aps() noexcept;
    bool krnl_remote_step_fn(void *raw) noexcept;
    bool krnl_remote_open_fn(void *raw) noexcept;
    bool krnl_remote_close_fn(void *raw) noexcept;
    void krnl_coord_lock(umach_kernel_runtime &rt) noexcept;
    void krnl_coord_unlock(umach_kernel_runtime &rt) noexcept;
    exit_act krnl_step_cpu_in_round(umach_kernel_runtime &rt, const vm::parallel_round &round, uint32_t vcpu_id,
                                    uint32_t pcpu_id, uint64_t deadline_ns, hv_exit &exit) noexcept;
    bool krnl_launch_ap_round_step(umach_kernel_runtime &rt, uint32_t target_pcpu, uint32_t vcpu_id,
                                   const vm::parallel_round *round, uint64_t deadline_ns) noexcept;
    smp_call_status krnl_join_ap_round_step(uint32_t target_pcpu, hv_exit &exit_out, exit_act &act_out,
                                            uint64_t &dt_ns_out) noexcept;
    smp_call_status krnl_call_ap_step(umach_kernel_runtime &rt, uint32_t target_pcpu, uint32_t vcpu_id,
                                      hv_exit &exit_out, exit_act &act_out) noexcept;
    smp_call_status krnl_call_ap_open(uint32_t target_pcpu) noexcept;
    smp_call_status krnl_call_ap_close(uint32_t target_pcpu) noexcept;

    /* ---- hvpp/mach/host_mem.cpp ---- */
    unsigned detect_phys_addr_bits() noexcept;
    bool krnl_guest_gpa_rw(void *ctx, uint64_t gpa, void *buf, size_t len, bool write) noexcept;
    bool krnl_gva_to_gpa(void *ctx, uint64_t cr0, uint64_t cr3, uint64_t gva, uint64_t &out_gpa) noexcept;
    bool krnl_guest_gva_read(void *, uint64_t gva, void *out, size_t len, const hv_sregs &sregs) noexcept;
    bool krnl_guest_gva_write(void *, uint64_t gva, const void *in, size_t len, const hv_sregs &sregs) noexcept;
    bool krnl_guest_gva_prepare_write(void *, uint64_t gva, size_t len, const hv_sregs &sregs,
                                      vcpu::write_span &out) noexcept;
    bool krnl_ram_range_owned(const umach_kernel_runtime &rt, uint64_t gpa, uint64_t len) noexcept;
    const mem_backend_ops &krnl_mem_backend_ops() noexcept;
    stage2_control_ops krnl_stage2_control_ops(umach_kernel_runtime &rt) noexcept;
    [[nodiscard]] bool krnl_retry_guest_pages(umach_kernel_runtime &rt) noexcept;
    const hv_instance_service &krnl_mem_service() noexcept;
    void krnl_mem_on_unbind(void *) noexcept;
    void krnl_mem_on_destroy(void *) noexcept;

    /* ---- hvpp/mach/host_nested.cpp ---- */
#ifdef SYLE_NESTED_VMX
    void krnl_nested_recover_entry_fault(umach_kernel_runtime &rt, uint32_t vcpu_id, const hv_exit &exit,
                                         exit_act &act) noexcept;
    bool krnl_nested_clear_vcpu_l2_vmcs(umach_kernel_runtime &rt, uint32_t vcpu_id, vp &hw) noexcept;
    bool krnl_nested_release_all_l2_vmcs(umach_kernel_runtime &rt) noexcept;
    bool krnl_nested_bind_vcpu(umach_kernel_runtime &rt, uint32_t vcpu_id, vcpu &vc) noexcept;
    void krnl_nested_on_quiesce_vcpu(umach_kernel_runtime &rt, uint32_t vcpu_id, bool drained_l2) noexcept;
#endif

    /* ---- hvpp/mach/host_devs.cpp ---- */
    const dev_ops &krnl_uart_ops() noexcept;
    const dev_ops &krnl_virtio_blk_ops() noexcept;
    const dev_ops &krnl_pci_cfg_ops() noexcept;
    const dev_ops &krnl_pci_cfg_data_ops() noexcept;
    const dev_ops &krnl_display_ops() noexcept;
    const dev_ops &krnl_fwcfg_ops() noexcept;
    struct vro_io krnl_vrt_io_ops(umach_kernel_runtime &rt) noexcept;
#ifdef SYLE_PERF
    void time_block_ops(umach_kernel_runtime &, vro_block_ops &) noexcept;
#endif
    bool build_minimal_smp_fwcfg(umach_kernel_runtime &rt, uint32_t vcpus) noexcept;
    void krnl_display_present_ramfb(umach_kernel_runtime &rt) noexcept;
    void krnl_display_clear_host(umach_kernel_runtime &rt) noexcept;

    /* ---- hvpp/mach/host_pci_vtd.cpp ---- */
    bool krnl_host_has_iommu() noexcept;
    dev_backend_ops krnl_dev_backend_ops() noexcept;
    void krnl_scan_and_register_pci(umach_kernel_runtime &rt) noexcept;
    bool krnl_assign_guest_pci_devices(umach_kernel_runtime &rt) noexcept;
    void krnl_snapshot_stopped_pci_devices(umach_kernel_runtime &rt) noexcept;
    bool krnl_restore_stopped_pci_devices(umach_kernel_runtime &rt) noexcept;
    bool krnl_revoke_guest_pci_devices(umach_kernel_runtime &rt) noexcept;
    void krnl_pt_deliver_pending_irqs(umach_kernel_runtime &rt) noexcept;
    bool krnl_pt_has_pending_rollback(const umach_kernel_runtime &rt) noexcept;
    io_status krnl_pt_guest_pci_cfg(umach_kernel_runtime &rt, uint8_t dev_fn, unsigned reg_off, uint8_t width,
                                    bool write, uint64_t &val) noexcept;

}  // namespace syle::mach::detail_rt

#endif /* SYLE_KERNEL */
#endif /* SYLE_VMM_RUNTIME_HPP */
