#include "exit_context.hpp"

namespace {

    syle_bus_pt_cfg build_pt_cfg(const syle_dev_exit_static &c, uint32_t pci_address) noexcept {
        syle_bus_pt_cfg pt{};
        if (c.pt_cfg_template) {
            pt = *c.pt_cfg_template;
            pt.address = pci_address;
        }
        return pt;
    }

    syle_uefi_pio build_common_pio(const syle_dev_exit_static &c, const syle_dev_exit_dynamic &d,
                                   const syle_bus_pt_cfg *pt_cfg) noexcept {
        syle_uefi_pio ops{};
        ops.devices = c.devices;
        ops.memory = c.memory;
        ops.smp_state = c.smp_state;
        ops.bsp = c.bsp;
        ops.console_io = c.console_io;
        ops.uart = c.uart;
        ops.legacy_write = c.legacy_write;
        ops.ps2_ops = c.ps2_ops;
        ops.ps2_observe = d.ps2_observe;
        ops.pt_io = c.pt_io;
        ops.fwcfg_info = c.fwcfg_info;
        ops.rtc_calendar = d.rtc_calendar;
        ops.irq_identity = c.irq_identity;
        ops.vm = d.vm;
        ops.piix = d.piix;
        ops.pt_cfg = pt_cfg;
        ops.read = c.read;
        ops.gpr = d.gpr;
        ops.elcr = c.elcr;
        ops.pci_address = d.pci_address;
        ops.disk = c.disk;
        ops.console = c.console;
        ops.smp = c.smp;
        ops.ps2 = c.ps2;
        ops.pic_active = d.pic_active;
        ops.irq_ready = d.irq_ready;
        ops.irq_masked = d.irq_masked;
        ops.retiring = c.retiring;
        ops.pt_port = c.pt_address;
        ops.write = c.write;
        ops.handle = c.bsp_handle;
        ops.trace = c.trace;
        return ops;
    }

}  // namespace

extern "C" {

bool syle_dev_exit_context_init(struct syle_dev_exit_context *ctx, const struct syle_dev_exit_static *cfg) {
    if (!ctx || !cfg || ctx->initialized)
        return false;
    ctx->cfg = *cfg;
    ctx->initialized = true;
    return true;
}

void syle_dev_exit_context_reset(struct syle_dev_exit_context *ctx) {
    if (!ctx)
        return;
    *ctx = syle_dev_exit_context{};
}

bool syle_dev_exit_bsp_pio(const struct syle_dev_exit_context *ctx, const struct firmware_exit_frame *f,
                           const struct syle_dev_exit_dynamic *dyn) {
    if (!ctx || !ctx->initialized || !f || !dyn)
        return false;
    const syle_bus_pt_cfg pt = build_pt_cfg(ctx->cfg, dyn->pci_address);
    const syle_uefi_pio ops = build_common_pio(ctx->cfg, *dyn, ctx->cfg.pt_cfg_template ? &pt : nullptr);
    return syle_uefi_pio_exit(f, &ops);
}

bool syle_dev_exit_ap_pio(const struct syle_dev_exit_context *ctx, const struct cpu_instruction *i,
                          const struct cpu_instruction_io *io, const struct syle_dev_exit_dynamic *dyn) {
    if (!ctx || !ctx->initialized || !i || !io || !dyn)
        return false;
    const syle_dev_exit_static &c = ctx->cfg;
    const syle_bus_pt_cfg pt = build_pt_cfg(c, dyn->pci_address);
    syle_dev_exit_dynamic ap_dyn = *dyn;
    ap_dyn.gpr = i->gpr;
    const syle_uefi_pio native = build_common_pio(c, ap_dyn, c.pt_cfg_template ? &pt : nullptr);

    vm_pio_binding binding{};
    binding.native = &native;
    binding.reset = c.reset;
    binding.ps2 = c.ps2;
    binding.pit2 = c.pit2;
    binding.rtc = c.rtc;
    binding.passthrough = c.passthrough;
    binding.passthrough_port = c.ap_pt_port;
    binding.legacy_pic = dyn->pic_active;
    binding.pci_address = dyn->pci_address;
    binding.default_pci_routes = true;
    binding.tick_legacy = c.tick_legacy;
    binding.irq_line = c.irq_line;
    binding.fetch = c.ap_fetch;
    binding.scalar = c.ap_scalar;
    binding.disk_port = c.ap_disk_port;
    binding.device = c.ap_device;
    return vm_pio_route(i, io, &binding);
}

struct syle_bus_ap_mmio syle_dev_exit_ap_mmio_view(const struct syle_dev_exit_context *ctx,
                                                   const struct syle_dev_exit_dynamic *dyn) {
    struct syle_bus_ap_mmio view{};
    if (!ctx || !ctx->initialized || !dyn)
        return view;
    const syle_dev_exit_static &c = ctx->cfg;
    view.devices = c.devices;
    view.clock = c.has_hpet_clock ? dyn->clock : nullptr;
    view.vm = dyn->vm;
    view.decode_mov = c.decode_mov;
    view.write = c.pic_write;
    view.pt_address = c.pt_address;
    view.pt_failure = c.pt_failure;
    view.pt_io = c.pt_io;
    view.ioapic = dyn->ioapic_active ? c.irq_mmio : nullptr;
    return view;
}

bool syle_dev_exit_bsp_mmio(const struct syle_dev_exit_context *ctx, const struct firmware_exit_frame *f,
                            const struct syle_dev_exit_dynamic *dyn) {
    if (!ctx || !ctx->initialized || !f || !dyn)
        return false;
    const syle_dev_exit_static &c = ctx->cfg;
    struct syle_bus_ap_mmio devices = syle_dev_exit_ap_mmio_view(ctx, dyn);
    /* BSP MMIO handles IOAPIC directly via syle_uefi_mmio::irq rather than devices.ioapic. */
    devices.ioapic = nullptr;

    syle_uefi_mmio ops{};
    ops.devices = &devices;
    ops.memory = c.memory;
    ops.caps = c.ept_caps;
    ops.legacy_pic_quiet = dyn->legacy_pic_quiet;
    ops.handoff = dyn->handoff;
    ops.gpr = dyn->gpr;
    ops.read = c.traced_rd;
    ops.cpu_query = c.cpu_query;
    ops.irq_handoff = c.irq_handoff;
    ops.irq = c.irq_mmio;
    ops.icr = c.icr_mmio;
    ops.lapic = c.lapic_mmio;
    ops.legacy = c.legacy_mmio;
    ops.trace = c.trace;
    ops.number = c.number;
    return syle_uefi_mmio_exit(f, &ops);
}

}  // extern "C"
