#include <cassert>
#include <cstdio>
#include <type_traits>

#include "../vm/devices/exit_context.hpp"

extern "C" bool syle_firmware_instruction_admit(unsigned reason, const struct firmware_exit_frame *f,
                                                void (*)(const char *)) {
    return f && f->reason == reason;
}
extern "C" bool syle_uefi_cmos(const struct syle_uefi_pio *, uint64_t *, const struct firmware_exit_frame *, bool) {
    return true;
}
extern "C" bool fpp_io(struct fpp_state *, uint64_t, uint64_t, uint64_t *, uint64_t, uint64_t, unsigned, void *, bool (*)(void *, uint32_t, uint64_t)) { return true; }
extern "C" bool syle_uefi_fwcfg(const struct syle_uefi_pio *, const struct firmware_exit_frame *) { return true; }
extern "C" bool syle_ps2_runtime_io(struct ps2_controller_state *, const struct ps2_controller_ops *, uint64_t *,
                                    uint64_t, uint64_t, unsigned, uint64_t, bool) {
    return true;
}
extern "C" bool syle_pci_pt_cpu_io(uint64_t *, uint64_t, uint64_t, unsigned, const struct syle_pci_pt_access_io *) {
    return true;
}
extern "C" bool syle_pci_pt_cpu_mmio(struct syle_pci_pt_failure *, const struct fmm_memory *, const struct fat_exit *,
                                     uint64_t *, unsigned, const struct syle_pci_pt_access_io *) {
    return true;
}
extern "C" bool syle_bus_hpet_mmio(const struct syle_bus_ap_mmio *, const struct fmm_memory *, const struct fat_exit *,
                                   uint64_t *) {
    return true;
}
extern "C" bool syle_uefi_legacy_mmio(const struct fmm_memory *, const struct fat_exit *, uint32_t, uint32_t,
                                      const struct syle_uefi_legacy_mmio *) {
    return true;
}
extern "C" bool syle_legacy_pit2_io(struct lpit2 *, bool *, uint64_t, uint64_t, uint64_t *, uint64_t, uint64_t,
                                    unsigned, bool (*)(void *, uint32_t, uint64_t)) {
    return true;
}
extern "C" bool syle_legacy_tick(struct vm_device_state *, const struct fct_state *, syle_legacy_irq_line) {
    return true;
}
extern "C" bool syle_uart_io(struct firmware_memory *, struct lpd_domain *, const struct syle_uart_io *, uint64_t *,
                             uint64_t, uint64_t, unsigned) {
    return true;
}
extern "C" bool lp80_io(struct lp80_state *, uint64_t *, uint64_t, uint64_t, uint64_t, uint64_t, unsigned, void *,
                        bool (*)(void *, uint32_t, uint64_t)) {
    return true;
}
extern "C" bool lpd_ports(struct lpd_domain *, uint64_t *, uint64_t, uint64_t, unsigned, uint64_t, void *,
                          bool (*)(void *, uint32_t, uint64_t)) {
    return true;
}
extern "C" bool fcon_port(const struct fcon_state *, uint16_t) { return false; }
extern "C" bool ps2_controller_io(struct ps2_controller_state *, uint64_t *, uint64_t, uint64_t, unsigned,
                                  const struct ps2_controller_ops *, bool) {
    return true;
}
extern "C" bool syle_vm_ctx_handle_pio(struct syle_vm_handle, uint32_t, uint64_t, uint64_t, uint32_t, uint8_t,
                                       uint32_t, uint64_t *, uint64_t, uint64_t, uint64_t, void *,
                                       bool (*)(void *, uint64_t)) {
    return true;
}
namespace syle::vm_runtime {
    bool console_cpu_config(fcon_state &, uint32_t, uint64_t *, uint64_t, uint64_t, unsigned,
                            const syle_console_io &) noexcept {
        return true;
    }
}  // namespace syle::vm_runtime

namespace {

    uint64_t g_last_wr_field = 0;
    uint64_t g_last_wr_val = 0;
    unsigned g_bsp_handle_calls = 0;
    enum syle_uefi_port g_last_bsp_route = SYLE_UEFI_PCI_PM;
    unsigned g_ap_dev_calls = 0;
    enum vm_pio_device g_last_ap_dev = VM_PIO_PCI_PM;
    unsigned g_irq_mmio_calls = 0;
    uint64_t g_mmio_phys = 0xfec00000u;

    bool mock_read(uint32_t field, uint64_t *out) {
        if (!out)
            return false;
        *out = (field == 0x2400u) ? g_mmio_phys : 0u;
        return true;
    }
    bool mock_write(uint32_t field, uint64_t val) {
        g_last_wr_field = field;
        g_last_wr_val = val;
        return true;
    }
    bool mock_bsp_handle(enum syle_uefi_port route, const struct firmware_exit_frame *, unsigned) {
        ++g_bsp_handle_calls;
        g_last_bsp_route = route;
        return true;
    }
    size_t mock_ap_fetch(void *, uint64_t, uint8_t *out) {
        out[0] = 0xe6u;
        return 1u;
    }
    bool mock_ap_scalar(void *, uint64_t, uint64_t, const uint8_t *, size_t) { return true; }
    bool mock_ap_device(void *, enum vm_pio_device dev, const struct vm_pio_request *) {
        ++g_ap_dev_calls;
        g_last_ap_dev = dev;
        return true;
    }
    bool mock_io_read(void *, uint32_t, uint64_t *out) {
        *out = 0u;
        return true;
    }
    bool mock_cpu_query(uint32_t *ecx, uint32_t *edx) {
        *ecx = 0u;
        *edx = 0u;
        return true;
    }
    bool mock_irq_mmio(const struct fmm_memory *, const struct fat_exit *, uint64_t, uint64_t *) {
        ++g_irq_mmio_calls;
        return true;
    }
    void mock_trace(const char *) {}
    void mock_number(uint64_t) {}

    void test_lifecycle_and_routing() {
        syle::vm_devices::exit_context ctx{};
        assert(!ctx.initialized());

        uint8_t elcr[2]{};
        syle_dev_exit_static cfg{};
        cfg.elcr = elcr;
        cfg.read = mock_read;
        cfg.traced_rd = mock_read;
        cfg.write = mock_write;
        cfg.bsp_handle = mock_bsp_handle;
        cfg.ap_fetch = mock_ap_fetch;
        cfg.ap_scalar = mock_ap_scalar;
        cfg.ap_device = mock_ap_device;
        cfg.cpu_query = mock_cpu_query;
        cfg.irq_mmio = mock_irq_mmio;
        cfg.trace = mock_trace;
        cfg.number = mock_number;
        cfg.disk = true;
        cfg.console = true;

        syle::vm_profile prof = syle::vm_profile::full_pc();
        prof.smp = true;
        prof.pci_passthrough = true;
        syle::vm_devices::apply_profile(cfg, prof);
        assert(cfg.smp && cfg.ps2 && cfg.reset && cfg.pit2 && cfg.rtc && cfg.passthrough);

        // Uninitialized context must reject routing
        uint64_t gpr[15]{};
        firmware_exit_frame f{};
        f.rip = 0x1000u;
        f.len = 2u;
        f.reason = 30u;
        f.q = (UINT64_C(0x4d0) << 16);
        syle_dev_exit_dynamic dyn{};
        dyn.gpr = gpr;
        assert(!ctx.bsp_pio(f, dyn));

        // Transactional init: first succeeds, second fails without mutating existing config
        assert(ctx.init(cfg));
        assert(ctx.initialized());
        syle_dev_exit_static bad{};
        assert(!ctx.init(bad));
        assert(ctx.initialized());

        // 1. BSP PIO: ELCR write (0x4d0) via unified context
        gpr[0] = 0x80u;
        gpr[3] = 0x4d0u;
        assert(ctx.bsp_pio(f, dyn));
        assert(elcr[0] == 0x80u && g_last_wr_field == 0x681eu && g_last_wr_val == 0x1002u);

        // 2. BSP PIO: Port 80 routes to SYLE_UEFI_ISA
        f.q = (UINT64_C(0x80) << 16);
        g_bsp_handle_calls = 0;
        assert(ctx.bsp_pio(f, dyn) && g_bsp_handle_calls == 1u && g_last_bsp_route == SYLE_UEFI_ISA);

        // 3. AP PIO: IMCR (0x22) routes via vm_pio_route
        cpu_instruction insn{};
        insn.gpr = gpr;
        insn.rip = 0x2000u;
        insn.length = 2u;
        insn.reason = 30u;
        insn.qualification = (UINT64_C(0x22) << 16);
        cpu_instruction_io cio{};
        cio.read = mock_io_read;
        g_ap_dev_calls = 0;
        assert(ctx.ap_pio(insn, cio, dyn) && g_ap_dev_calls == 1u && g_last_ap_dev == VM_PIO_IMCR);

        // 4. BSP MMIO: IOAPIC page (0xfec00000) routes to irq_mmio
        firmware_exit_frame mf{};
        mf.rip = 0x3000u;
        mf.reason = 48u;
        dyn.legacy_pic_quiet = true;
        g_mmio_phys = 0xfec00000u;
        g_irq_mmio_calls = 0;
        assert(ctx.bsp_mmio(mf, dyn) && g_irq_mmio_calls == 1u);

        // 5. AP MMIO view projects ioapic only when ioapic_active == true
        dyn.ioapic_active = false;
        struct syle_bus_ap_mmio view0 = ctx.ap_mmio_view(dyn);
        assert(view0.ioapic == nullptr);
        dyn.ioapic_active = true;
        struct syle_bus_ap_mmio view1 = ctx.ap_mmio_view(dyn);
        assert(view1.ioapic == mock_irq_mmio);

        // 6. Reset clears context and rejects subsequent exits
        ctx.reset();
        assert(!ctx.initialized());
        assert(!ctx.bsp_pio(f, dyn));
    }

}  // namespace

static_assert(!std::is_copy_constructible_v<syle::vm_devices::exit_context>);
static_assert(!std::is_copy_assignable_v<syle::vm_devices::exit_context>);
static_assert(!std::is_move_constructible_v<syle::vm_devices::exit_context>);
static_assert(!std::is_move_assignable_v<syle::vm_devices::exit_context>);

template <class T>
concept can_init_rvalue = requires(T &&t, const syle_dev_exit_static &c) {
    static_cast<T &&>(t).init(c);
};
template <class T>
concept can_bsp_pio_rvalue = requires(T &&t, const firmware_exit_frame &f, const syle_dev_exit_dynamic &d) {
    static_cast<T &&>(t).bsp_pio(f, d);
};
template <class T>
concept can_ap_mmio_view_rvalue_dyn = requires(const T &t) {
    t.ap_mmio_view(syle_dev_exit_dynamic{});
};

static_assert(!can_init_rvalue<syle::vm_devices::exit_context>);
static_assert(!can_bsp_pio_rvalue<syle::vm_devices::exit_context>);
static_assert(!can_ap_mmio_view_rvalue_dyn<syle::vm_devices::exit_context>);

int main() {
    test_lifecycle_and_routing();
    std::puts("Device exit_context: transactional init, BSP/AP PIO & MMIO routing, lifetime guards PASS");
    return 0;
}
