#ifndef SYLE_LINUX_UAPI_H
#define SYLE_LINUX_UAPI_H
#include <linux/ioctl.h>
#include "../common/vmx_session.h"
#include "../../include/syle/pci_inventory.h"

#define SYLE_HOST_OS_CAPS (SYLE_HOST_CAP_VMX_CYCLE | SYLE_HOST_CAP_ALLOW_NESTED | SYLE_HOST_CAP_PCI_INVENTORY)

/* Common cross-OS VMX self-test operation. */
#define SYLE_IOCTL_CYCLE _IOR('S', SYLE_HOST_OP_CYCLE, struct syle_vmx_result)
/* Linux-only platform extension: host PCI topology inventory. */
#define SYLE_IOCTL_PCI _IOR('S', SYLE_HOST_OP_LINUX_PCI, struct syle_pci_inventory)
#endif
