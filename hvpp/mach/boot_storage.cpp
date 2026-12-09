#include "boot_storage.h"
#include "../../hv/uefi_platform_abi.h"
extern "C" {
#include "../vm/devices/virtio_blk/ram_adapter.h"
}
bool syle_uefi_select_boot_storage(bool has_nvme,struct vfr *ram,uint32_t *bar,uint16_t *command,
                                   bool *disk_attached,void (*log)(const char *)){
 if(!has_nvme)return true;
 if(!syle_uefi_machine_select_storage(SYLE_STORAGE_PASSTHROUGH_NVME))return false;
 // Hide only the guest transport. Retain the host store for flush/reap and warm restart.
 vfr_abort(ram);
 if(bar)*bar=0;
 if(command)*command=0;
 *disk_attached=false;
 log("[5/6] STORAGE: Default PCIe NVMe passthrough active (legacy virtio_blk detached)\n");
 return true;
}
