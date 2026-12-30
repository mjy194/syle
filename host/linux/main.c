#include <linux/module.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/capability.h>
#include <linux/mutex.h>
#include <linux/cpu.h>
#include <linux/slab.h>
#include <linux/io.h>
#include <linux/pci.h>
#include <asm/msr.h>
#include <asm/processor.h>
#include <asm/special_insns.h>
#include "uapi.h"

static void host_cpuid(u32 leaf, u32 *a, u32 *b, u32 *c, u32 *d)
{
    asm volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(0));
}
static syle_u64 host_msr(u32 reg)
{
    u32 lo, hi;
    asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(reg));
    return ((syle_u64)hi << 32) | lo;
}
static DEFINE_MUTEX(cycle_lock);
static bool vmx_quarantined;
static bool allow_nested;
module_param(allow_nested, bool, 0600);
MODULE_PARM_DESC(allow_nested, "Allow VMX self-test when CPUID hypervisor bit is set");
struct cycle { void *on, *vmcs; struct syle_vmx_result result; };
static void set_cr4(void *unused, syle_u64 v) { (void)unused; __write_cr4(v); }
#define VMX_OP(name, insn) \
static unsigned name(void *unused, syle_u64 pa) { \
    unsigned char fail; (void)unused; \
    asm volatile(insn " %1; setna %0" : "=qm"(fail) : "m"(pa) : "cc", "memory"); \
    return fail; \
}
VMX_OP(vmx_on, "vmxon")
VMX_OP(vmx_clear, "vmclear")
VMX_OP(vmx_load, "vmptrld")
static unsigned vmx_current(void *unused, syle_u64 *pa)
{
    unsigned char fail; (void)unused;
    asm volatile("vmptrst %1; setna %0" : "=qm"(fail), "=m"(*pa) : : "cc", "memory");
    return fail;
}
static unsigned vmx_off(void *unused)
{
    unsigned char fail; (void)unused;
    asm volatile("vmxoff; setna %0" : "=qm"(fail) : : "cc", "memory");
    return fail;
}
static bool probe_requires_32bit_phys(void)
{
    u32 a, b, ecx, d;
    bool intel_vmx, hypervisor;
    host_cpuid(0, &a, &b, &ecx, &d);
    intel_vmx = b == 0x756e6547 && d == 0x49656e69 && ecx == 0x6c65746e;
    host_cpuid(1, &a, &b, &ecx, &d);
    intel_vmx &= !!(ecx & (1u << 5));
    hypervisor = !!(ecx & (1u << 31));
    if (!intel_vmx || (hypervisor && !allow_nested))
        return false;
    return syle_vmx_requires_32bit_phys(host_msr(0x480)) != 0;
}
static void run_cycle(void *opaque)
{
    struct cycle *t = opaque;
    struct syle_vmx_caps c = {0};
    const struct syle_vmx_ops ops = {NULL, set_cr4, vmx_on, vmx_clear, vmx_load, vmx_current, vmx_off};
    u32 a, b, ecx, d;
    unsigned long flags;
    local_irq_save(flags);
    t->result.cpu = smp_processor_id();
    host_cpuid(0, &a, &b, &ecx, &d);
    c.intel_vmx = b == 0x756e6547 && d == 0x49656e69 && ecx == 0x6c65746e;
    host_cpuid(1, &a, &b, &ecx, &d);
    c.intel_vmx &= !!(ecx & (1u << 5));
    c.hypervisor = !!(ecx & (1u << 31));
    c.flags = allow_nested ? SYLE_VMX_GATE_ALLOW_NESTED : 0u;
    c.cr0 = read_cr0(); c.cr4 = __read_cr4();
    c.physical_bits = boot_cpu_data.x86_phys_bits;
    if (c.intel_vmx && (!c.hypervisor || allow_nested)) {
        c.feature = host_msr(0x3a); c.basic = host_msr(0x480);
        c.cr0_fixed0 = host_msr(0x486); c.cr0_fixed1 = host_msr(0x487);
        c.cr4_fixed0 = host_msr(0x488); c.cr4_fixed1 = host_msr(0x489);
        *(u32 *)t->on = *(u32 *)t->vmcs = (u32)c.basic & 0x7fffffff;
    }
    syle_vmx_cycle(&c, virt_to_phys(t->on), virt_to_phys(t->vmcs), &ops, &t->result);
    local_irq_restore(flags);
}
static long pci_inventory(unsigned long arg)
{
    struct syle_pci_inventory *out;
    struct pci_dev *dev = NULL;
    long ret = 0;
    out = kzalloc(sizeof(*out), GFP_KERNEL);
    if (!out) return -ENOMEM;
    out->abi = SYLE_PCI_ABI;
    /* Serialize against PCI add/remove/rescan; the iterator holds references. */
    pci_lock_rescan_remove();
    for_each_pci_dev(dev) {
        struct syle_pci_device *v;
        unsigned i, bars;
        out->total++;
        if (out->count == SYLE_PCI_MAX_DEVICES) {
            out->flags |= SYLE_PCI_TRUNCATED;
            continue;
        }
        v = &out->devices[out->count++];
        v->segment = pci_domain_nr(dev->bus);
        v->bdf = (dev->bus->number << 8) | dev->devfn;
        v->id = dev->vendor | ((unsigned)dev->device << 16);
        v->class_revision = (dev->class << 8) | dev->revision;
        v->header_type = dev->hdr_type | (dev->multifunction ? 0x80 : 0);
        if (dev->bus->self) {
            struct pci_dev *parent = dev->bus->self;
            v->parent_bdf = (parent->bus->number << 8) | parent->devfn;
            v->flags |= SYLE_PCI_PARENT_VALID;
        }
        v->msi = pci_find_capability(dev, PCI_CAP_ID_MSI);
        v->msix = pci_find_capability(dev, PCI_CAP_ID_MSIX);
        v->pcie = pci_find_capability(dev, PCI_CAP_ID_EXP);
        bars = dev->hdr_type == PCI_HEADER_TYPE_NORMAL ? 6 :
               dev->hdr_type == PCI_HEADER_TYPE_BRIDGE ? 2 : 0;
        for (i = 0; i < bars; i++)
            if (pci_read_config_dword(dev, PCI_BASE_ADDRESS_0 + 4 * i, &v->bars[i]))
                ret = -EIO;
        if (dev->hdr_type == PCI_HEADER_TYPE_BRIDGE &&
            pci_read_config_dword(dev, PCI_PRIMARY_BUS, &v->bridge_buses)) ret = -EIO;
    }
    pci_unlock_rescan_remove();
    if (!ret && copy_to_user((void __user *)arg, out, sizeof(*out))) ret = -EFAULT;
    kfree(out);
    return ret;
}
static long syle_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    struct cycle t = {0};
    int ret;
    gfp_t gfp;
    bool retain_pages = false;
    (void)file;
    if (!capable(CAP_SYS_ADMIN)) return -EPERM;
    if (cmd == SYLE_IOCTL_PCI) return pci_inventory(arg);
    if (cmd != SYLE_IOCTL_CYCLE) return -ENOTTY;
    if (mutex_lock_interruptible(&cycle_lock)) return -ERESTARTSYS;
    if (vmx_quarantined) {
        t.result.abi = SYLE_HOST_ABI;
        t.result.step = SYLE_STEP_GATE;
        t.result.error = SYLE_QUARANTINED;
        ret = copy_to_user((void __user *)arg, &t.result, sizeof(t.result)) ? -EFAULT : 0;
        goto out;
    }
    gfp = GFP_KERNEL | (probe_requires_32bit_phys() ? GFP_DMA32 : 0);
    t.on = (void *)get_zeroed_page(gfp);
    t.vmcs = (void *)get_zeroed_page(gfp);
    if (!t.on || !t.vmcs) { ret = -ENOMEM; goto out; }
    cpus_read_lock();
    ret = smp_call_function_single(cpumask_first(cpu_online_mask), run_cycle, &t, 1);
    cpus_read_unlock();
    if (!ret && t.result.error == SYLE_QUARANTINED) {
        vmx_quarantined = true;
        retain_pages = true;
    }
    if (!ret && copy_to_user((void __user *)arg, &t.result, sizeof(t.result))) ret = -EFAULT;
out:
    if (!retain_pages) {
        if (t.on) free_page((unsigned long)t.on);
        if (t.vmcs) free_page((unsigned long)t.vmcs);
    }
    mutex_unlock(&cycle_lock);
    return ret;
}
static const struct file_operations syle_fops = {
    .owner = THIS_MODULE, .unlocked_ioctl = syle_ioctl, .llseek = noop_llseek,
};
static struct miscdevice syle_device = {
    .minor = MISC_DYNAMIC_MINOR, .name = "syle-vmx", .fops = &syle_fops, .mode = 0600,
};
static int __init syle_init(void) { return misc_register(&syle_device); }
static void __exit syle_exit(void) { misc_deregister(&syle_device); }
module_init(syle_init);
module_exit(syle_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Syle L0 VMX lifecycle test adapter (no guest execution)");
