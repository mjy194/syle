#ifndef SYLE_LINUX_UAPI_H
#define SYLE_LINUX_UAPI_H
#include <linux/ioctl.h>
#include "../common/vmx_session.h"
#include "../../include/syle/pci_inventory.h"
#define SYLE_IOCTL_PCI _IOR('S', 0x81, struct syle_pci_inventory)
#define SYLE_IOCTL_CYCLE _IOR('S', 0x80, struct syle_vmx_result)
#endif
