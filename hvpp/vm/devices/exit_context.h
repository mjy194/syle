#ifndef SYLE_VM_DEVICES_EXIT_CONTEXT_H
#define SYLE_VM_DEVICES_EXIT_CONTEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../ap_runtime.h"
#include "../bus_legacy.h"
#include "../uefi_exits.h"
#include "pio_router.h"

#ifdef __cplusplus
extern "C++" {
extern "C" {
#endif

/* Mainboard IMCR (0x22/0x23) control port wiring shared by BSP and AP exits. */
struct syle_dev_exit_imcr {
    uint8_t *index;
    uint8_t *value;
    void *ctx;
    size_t (*fetch)(void *, uint64_t, uint8_t[15]);
    bool (*write)(void *, uint32_t, uint64_t);
};

/* Per-VM static AP vCPU-private LAPIC/ICR MMIO wiring. */
struct syle_dev_exit_ap_mmio_static {
    bool (*decode_apic)(const struct fmm_memory *, const struct fat_exit *, const uint64_t *,
                        struct guest_mmio_mov *);
    struct guest_apic *(*lookup)(unsigned);
    void (*delivered)(unsigned, unsigned, unsigned, bool, bool);
    unsigned *svr_changes;
    bool (*eoi)(unsigned);
    void (*timer_trace)(unsigned, const struct guest_apic *, uint64_t, uint64_t);
    unsigned cpu_count;
    bool allow_nmi;
    bool advanced_ept;
};

/* Per-VM static device exit wiring initialized once during runtime assembly.
 * Contains zero compile-time guest OS macros; all capabilities and routes are data. */
struct syle_dev_exit_static {
    struct vm_device_state *devices;
    struct firmware_memory *memory;
    struct firmware_smp_state *smp_state;
    struct firmware_vcpu_execution *bsp;
    uint8_t *elcr;

    const struct syle_console_io *console_io;
    const struct syle_uart_io *uart;
    const struct ps2_controller_ops *ps2_ops;
    const struct syle_pci_pt_access_io *pt_io;
    const struct syle_bus_pt_cfg *pt_cfg_template;
    const struct syle_uefi_legacy_mmio *legacy_mmio;

    struct syle_pci_pt_failure *pt_failure;
    bool (*pt_address)(uint64_t, bool);
    bool (*ap_pt_port)(void *, unsigned);

    bool (*legacy_write)(void *, uint32_t, uint64_t);
    bool (*pic_write)(void *, uint32_t, uint64_t);
    bool (*read)(uint32_t, uint64_t *);
    bool (*traced_rd)(uint32_t, uint64_t *);
    bool (*write)(uint32_t, uint64_t);
    bool (*irq_identity)(void);

    bool (*retiring)(uint64_t, uint64_t, uint64_t, bool *);
    bool (*bsp_handle)(enum syle_uefi_port, const struct firmware_exit_frame *, unsigned);

    size_t (*ap_fetch)(void *, uint64_t, uint8_t *);
    bool (*ap_scalar)(void *, uint64_t, uint64_t, const uint8_t *, size_t);
    bool (*ap_disk_port)(void *, unsigned);
    bool (*ap_device)(void *, enum vm_pio_device, const struct vm_pio_request *);
    syle_legacy_irq_line irq_line;

    bool (*decode_mov)(const struct fmm_memory *, const struct fat_exit *, const uint64_t *,
                       struct guest_mmio_mov *, uint64_t, unsigned);
    bool (*cpu_query)(uint32_t *, uint32_t *);
    bool (*irq_handoff)(void);
    bool (*irq_mmio)(const struct fmm_memory *, const struct fat_exit *, uint64_t, uint64_t *);
    bool (*icr_mmio)(const struct fmm_memory *, const struct fat_exit *);
    bool (*lapic_mmio)(const struct fmm_memory *, const struct fat_exit *);

    void (*trace)(const char *);
    void (*number)(uint64_t);

    struct syle_dev_exit_imcr imcr;
    struct syle_dev_exit_ap_mmio_static ap_mmio;

    uint64_t ept_caps;
    bool smp;
    bool ps2;
    bool disk;
    bool console;
    bool passthrough;
    bool reset;
    bool pit2;
    bool rtc;
    bool tick_legacy;
    bool fwcfg_info;
    bool has_hpet_clock;
};

/* Per-exit dynamic snapshot supplied on each BSP/AP PIO or MMIO exit. */
struct syle_dev_exit_dynamic {
    struct syle_vm_handle vm;
    uint64_t *gpr;
    const struct syle_bus_bsp_piix *piix;
    const struct syle_hpet_clock_io *clock;
    bool *handoff;
    uint32_t pci_address;
    bool ps2_observe;
    bool rtc_calendar;
    bool pic_active;
    bool irq_ready;
    bool irq_masked;
    bool legacy_pic_quiet;
    bool ioapic_active;
};

/* Per-exit AP MMIO dynamic snapshot separating shared device state from vCPU-private LAPIC state. */
struct syle_dev_exit_ap_mmio_dynamic {
    struct syle_dev_exit_dynamic shared;
    struct ft100_mmio *timer;
    struct guest_apic *lapic;
    uint64_t *gpr;
    uint64_t rip, qualification, epoch, reference, origin;
    uint64_t *operand;
    uint32_t *value;
    uint64_t *backlog;
    volatile uint8_t *tpr_shadow;
    unsigned id;
    bool handoff;
};

struct syle_dev_exit_context {
    struct syle_dev_exit_static cfg;
    bool initialized;
};

/* Transactional init: rejects null/already-initialized context without mutating existing state. */
bool syle_dev_exit_context_init(struct syle_dev_exit_context *ctx, const struct syle_dev_exit_static *cfg);
void syle_dev_exit_context_reset(struct syle_dev_exit_context *ctx);

bool syle_dev_exit_handle_imcr(const struct syle_dev_exit_context *ctx, uint64_t g[15], uint64_t rip,
                               uint64_t qualification, unsigned len);
bool syle_dev_exit_bsp_pio(const struct syle_dev_exit_context *ctx, const struct firmware_exit_frame *f,
                           const struct syle_dev_exit_dynamic *dyn);
bool syle_dev_exit_ap_pio(const struct syle_dev_exit_context *ctx, const struct cpu_instruction *i,
                          const struct cpu_instruction_io *io, const struct syle_dev_exit_dynamic *dyn);
bool syle_dev_exit_bsp_mmio(const struct syle_dev_exit_context *ctx, const struct firmware_exit_frame *f,
                            const struct syle_dev_exit_dynamic *dyn);
struct syle_bus_ap_mmio syle_dev_exit_ap_mmio_view(const struct syle_dev_exit_context *ctx,
                                                   const struct syle_dev_exit_dynamic *dyn);
bool syle_dev_exit_ap_mmio(const struct syle_dev_exit_context *ctx,
                           const struct syle_dev_exit_ap_mmio_dynamic *dyn);

#ifdef __cplusplus
}
#endif


#ifdef __cplusplus
#include "../vm_profile.h"

namespace syle::vm_devices {

    /* Project pure VM profile flags onto static device exit configuration. */
    inline void apply_profile(syle_dev_exit_static &cfg, const syle::vm_profile &profile) noexcept {
        cfg.smp = profile.smp;
        cfg.ps2 = profile.native_irq_policy;
        cfg.reset = profile.native_irq_policy;
        cfg.pit2 = profile.native_irq_policy;
        cfg.rtc = profile.native_irq_policy;
        cfg.passthrough = profile.pci_passthrough;
        cfg.ap_mmio.allow_nmi = profile.native_irq_policy;
    }

    /* Non-copyable, non-movable per-VM device exit routing context.
     * All operations require a live lvalue context to prevent dangling borrows. */
    class exit_context final {
        public:
            constexpr exit_context() noexcept = default;
            exit_context(const exit_context &) = delete;
            exit_context &operator=(const exit_context &) = delete;
            exit_context(exit_context &&) = delete;
            exit_context &operator=(exit_context &&) = delete;

            [[nodiscard]] bool init(const syle_dev_exit_static &cfg) & noexcept {
                return syle_dev_exit_context_init(&_ctx, &cfg);
            }
            bool init(const syle_dev_exit_static &) && = delete;

            void reset() & noexcept {
                syle_dev_exit_context_reset(&_ctx);
            }
            void reset() && = delete;

            [[nodiscard]] bool initialized() const noexcept {
                return _ctx.initialized;
            }

            [[nodiscard]] bool handle_imcr(uint64_t g[15], uint64_t rip, uint64_t qualification,
                                           unsigned len) const & noexcept {
                return syle_dev_exit_handle_imcr(&_ctx, g, rip, qualification, len);
            }
            bool handle_imcr(uint64_t[15], uint64_t, uint64_t, unsigned) const && = delete;

            [[nodiscard]] bool bsp_pio(const firmware_exit_frame &f, const syle_dev_exit_dynamic &dyn) const & noexcept {
                return syle_dev_exit_bsp_pio(&_ctx, &f, &dyn);
            }
            bool bsp_pio(const firmware_exit_frame &, const syle_dev_exit_dynamic &) const && = delete;

            [[nodiscard]] bool ap_pio(const cpu_instruction &i, const cpu_instruction_io &io,
                                      const syle_dev_exit_dynamic &dyn) const & noexcept {
                return syle_dev_exit_ap_pio(&_ctx, &i, &io, &dyn);
            }
            bool ap_pio(const cpu_instruction &, const cpu_instruction_io &,
                        const syle_dev_exit_dynamic &) const && = delete;

            [[nodiscard]] bool bsp_mmio(const firmware_exit_frame &f,
                                        const syle_dev_exit_dynamic &dyn) const & noexcept {
                return syle_dev_exit_bsp_mmio(&_ctx, &f, &dyn);
            }
            bool bsp_mmio(const firmware_exit_frame &, const syle_dev_exit_dynamic &) const && = delete;

            /* Returned struct syle_bus_ap_mmio borrows pointers owned by this context and dyn. */
            [[nodiscard]] struct syle_bus_ap_mmio ap_mmio_view(const syle_dev_exit_dynamic &dyn) const & noexcept {
                return syle_dev_exit_ap_mmio_view(&_ctx, &dyn);
            }
            struct syle_bus_ap_mmio ap_mmio_view(const syle_dev_exit_dynamic &) const && = delete;
            struct syle_bus_ap_mmio ap_mmio_view(const syle_dev_exit_dynamic &&) const & = delete;

            [[nodiscard]] bool ap_mmio(const syle_dev_exit_ap_mmio_dynamic &dyn) const & noexcept {
                return syle_dev_exit_ap_mmio(&_ctx, &dyn);
            }
            bool ap_mmio(const syle_dev_exit_ap_mmio_dynamic &) const && = delete;

            const syle_dev_exit_context &raw() const & noexcept {
                return _ctx;
            }
            const syle_dev_exit_context &raw() const && = delete;

        private:
            syle_dev_exit_context _ctx{};
    };

}  // namespace syle::vm_devices
}
#endif /* __cplusplus */

#endif /* SYLE_VM_DEVICES_EXIT_CONTEXT_H */
