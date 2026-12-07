#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "../hv/arch_state.h"
#include "exit_dispatch.h"

#ifdef __cplusplus
    extern "C" {
#endif

    struct vm_device_state;
    struct vm_device_state *syle_vm_create_devices(void);
    struct lpit2;
    struct linux_uart;
    struct lpic_state;
    struct lpd_domain;
    struct hpet_device;
    struct hpet_delivery;
    struct hpet_access_guard;
    struct lp80_state;
    struct fcr_state;
    struct fcr_access_guard;
    struct fwc_state;
    struct ps2_controller_state;
    struct fpp_state;
    struct fcon_state;
    struct routed_ioapic_state;
    struct vrt;
    struct vrwt;
    struct firmware_block_access;
    struct firmware_block_work;

    struct syle_vm_device_bindings {
            struct lpit2 *pit2;
            struct linux_uart *uart;
            struct lpic_state *pic;
            struct lpd_domain *legacy;
            struct hpet_device *hpet;
            struct hpet_delivery *hpet_deliv;
            struct hpet_access_guard *hpet_guard;
            struct lp80_state *post;
            struct fcr_state *rtc;
            struct fcr_access_guard *rtc_guard;
            struct fwc_state *fwcfg;
            struct ps2_controller_state *ps2;
            struct fpp_state *pci;
            struct fcon_state *console;
            struct routed_ioapic_state *ioapic;
            struct vrt *disk_readonly;
            struct vrwt *disk_writable;
            struct firmware_block_access *disk_access;
            struct firmware_block_work *block_work;
    };

    struct syle_vm_irq_sink {
            void *ctx;
            void (*raise_irq)(void *ctx, uint32_t gsi, bool level);
            void (*request_reset)(void *ctx);
            void (*request_poweroff)(void *ctx);
    };

    /* Bind and start the VM's monotonic virtual clock against a host time source. */
    bool syle_vm_bind_clock(void *ctx, bool (*sample_ns)(void *, uint64_t *));
    bool syle_vm_clock_now_ns(uint64_t *out);

    /* Bind/unbind the resident VM device multiplexer for the active VM generation. */
    bool syle_vm_bind_devices(const struct syle_vm_device_bindings *devs, const struct syle_vm_irq_sink *sink);
    bool syle_vm_unbind_devices(void);

    /* Route guest PIO/MMIO exits and time ticks through the bound vdev. */
    bool syle_vm_handle_pio(uint64_t rip, uint64_t qualification, uint32_t insn_len, uint8_t cpl, uint32_t exit_reason,
                            uint64_t *rax, uint64_t rdx, uint64_t vm_now_ticks, uint64_t guest_rflags, void *rip_ctx,
                            bool (*commit_rip)(void *, uint64_t));
    bool syle_vm_handle_mmio(uint64_t gpa, unsigned width, bool write, uint64_t *value, uint64_t vm_now_100ns,
                             void *commit_ctx, bool (*commit_insn)(void *, uint64_t));
    bool syle_vm_poll_devices(uint64_t vm_now_ticks, uint64_t vm_now_100ns);

    /* Non-singleton per-VM runtime handle for forward execution without global management() lookups. */
    /* Value token; owning VMM storage must outlive every issued token. */
    struct syle_vm_handle {
            void *owner;
            uint64_t generation;
    };

    struct vm_cpu_result {
            enum lvs_result status;
            struct vm_exit_info exit;
    };

    /* Called by a pinned executor within an active VM run. The outer run joins
     * all executors before returning; bank must be owned by this logical CPU. */
    struct vm_cpu_result syle_vm_ctx_enter_cpu(
        struct syle_vm_handle, uint32_t id, uint32_t owner_cpu, struct lvs_state *bank, const struct lvs_ops *ops,
        enum lvs_result (*execute)(void *, struct lvs_state *, const struct lvs_ops *), void *context);
    struct vm_exit_info;

    struct syle_vm_handle syle_vm_active_handle(void);
    bool syle_vm_ctx_bind_exits(struct syle_vm_handle, const struct vm_exit_handlers *);
    enum vm_exit_action syle_vm_ctx_dispatch_exit(struct syle_vm_handle, const struct vm_exit_info *);
    bool syle_vm_ctx_clock_now_ns(struct syle_vm_handle vm, uint64_t *out);
    bool syle_vm_ctx_handle_pio(struct syle_vm_handle vm, uint32_t cpu_id, uint64_t rip, uint64_t qualification,
                                uint32_t insn_len, uint8_t cpl, uint32_t exit_reason, uint64_t *rax, uint64_t rdx,
                                uint64_t vm_now_ticks, uint64_t guest_rflags, void *rip_ctx,
                                bool (*commit_rip)(void *, uint64_t));
    bool syle_vm_ctx_handle_mmio(struct syle_vm_handle vm, uint32_t cpu_id, uint64_t gpa, unsigned width, bool write,
                                 uint64_t *value, uint64_t vm_now_100ns, void *commit_ctx,
                                 bool (*commit_insn)(void *, uint64_t));
    bool syle_vm_ctx_poll_devices(struct syle_vm_handle vm, uint32_t cpu_id, uint64_t vm_now_ticks,
                                  uint64_t vm_now_100ns);

#ifdef __cplusplus
    }
#endif
