#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "../hv/abi/arch_state.h"
#include "exit_dispatch.h"

#ifdef __cplusplus
    extern "C" {
#endif

    struct vm_device_state;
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

    struct vm_exit_info;


#ifdef __cplusplus
    }
#endif
