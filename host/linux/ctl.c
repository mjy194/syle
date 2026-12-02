#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <string.h>
#include "uapi.h"
static int list_pci(int fd)
{
    struct syle_pci_inventory inventory = {0};
    if (ioctl(fd, SYLE_IOCTL_PCI, &inventory)) { perror("PCI inventory"); return 1; }
    if (inventory.abi != SYLE_PCI_ABI || inventory.count > SYLE_PCI_MAX_DEVICES) return 1;
    printf("PCI count=%u total=%u truncated=%u\n", inventory.count, inventory.total,
           !!(inventory.flags & SYLE_PCI_TRUNCATED));
    for (unsigned i = 0; i < inventory.count; i++) {
        const struct syle_pci_device *v = &inventory.devices[i];
        printf("%04x:%02x:%02x.%u %04x:%04x class=%06x MSI=%02x MSI-X=%02x PCIe=%02x",
               v->segment, v->bdf >> 8, (v->bdf >> 3) & 31, v->bdf & 7,
               v->id & 0xffff, v->id >> 16, v->class_revision >> 8, v->msi, v->msix, v->pcie);
        if (v->flags & SYLE_PCI_PARENT_VALID)
            printf(" parent=%04x:%02x:%02x.%u", v->segment, v->parent_bdf >> 8,
                   (v->parent_bdf >> 3) & 31, v->parent_bdf & 7);
        putchar('\n');
    }
    return !!(inventory.flags & SYLE_PCI_TRUNCATED);
}
int main(int argc, char **argv)
{
    struct syle_vmx_result result = {0};
    int fd, ret;
    if (argc != 2 || (strcmp(argv[1], "cycle") && strcmp(argv[1], "pci"))) {
        fprintf(stderr, "usage: %s cycle|pci\n", argv[0]); return 2;
    }
    fd = open("/dev/syle-vmx", O_RDWR | O_CLOEXEC);
    if (fd < 0) { perror("open /dev/syle-vmx"); return 1; }
    if (!strcmp(argv[1], "pci")) { ret = list_pci(fd); close(fd); return ret; }
    ret = ioctl(fd, SYLE_IOCTL_CYCLE, &result);
    if (ret) perror("VMX cycle");
    close(fd);
    if (ret) return 1;
    printf("abi=%u cpu=%u step=%u error=%u instruction_status=%u basic=%llx\n",
           result.abi, result.cpu, result.step, result.error, result.instruction_status, result.basic);
    return result.abi != SYLE_HOST_ABI || result.error || result.step != SYLE_STEP_DONE;
}
