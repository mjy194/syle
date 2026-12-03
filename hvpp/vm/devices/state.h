#pragma once
#ifdef __cplusplus
    extern "C" {
#endif

    #include "../../../hv/devices/pci_serial.h"
    #include "../../../hv/devices/virtio_blk/access.h"
    #include "../../../hv/devices/virtio_blk/rw_transport.h"
    #include "../../../hv/devices/virtio_blk/transport.h"
    #include "../../../hv/devices/virtio_blk/work.h"
    #include "../../../hv/firmware_cmos_access.h"
    #include "../../../hv/firmware_piix_pm.h"
    #include "../../../hv/linux_port80.h"
    #include "../../../hv/platform/legacy_isa.h"
    #include "fwcfg_state.h"
    #include "hpet.h"
    #include "ioapic_state.h"
    #include "pic/masked.h"
    #include "pit/channel2.h"
    #include "ps2.h"

#ifdef __cplusplus
    }
#endif

/* VM-resident device models and work receipts. Resource pointers are borrowed
 * until explicit detach; adapters borrow this bank until teardown. */
struct vm_device_state {
        struct hpet_device hpet;
        struct hpet_delivery hpet_delivery;
        struct hpet_access_guard hpet_access;
        struct lpic_state pic;
        struct lpd_domain legacy;
        bool legacy_ready;
        struct lpit2 pit2;
        bool pit2_ready;
        struct fpp_state pci;
        struct fcr_state rtc;
        struct fcr_access_guard rtc_access;
        struct fcon_state console;
        struct lp80_state post;
        struct ps2_controller_state ps2;
        struct routed_ioapic_state ioapic;
        struct fwc_state firmware_config;
        struct vrt disk_readonly;
        struct vrwt disk_writable;
        struct firmware_block_access disk_access;
        struct firmware_block_work block_work;
        /* Cleared only after work drains and the Guest RAM adapter is aborted. */
        bool disk_attached;
};
