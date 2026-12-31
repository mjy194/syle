#include <ntddk.h>
#include <wdmsec.h>
#include <intrin.h>
#include "uapi.h"

DRIVER_INITIALIZE DriverEntry;
static FAST_MUTEX cycle_lock;
static volatile LONG vmx_quarantined;
static UNICODE_STRING link_name = RTL_CONSTANT_STRING(L"\\DosDevices\\SyleVmx");
static const GUID device_guid = {0x2b8bd1b6,0xb90a,0x4ac2,{0x92,0x59,0x32,0x35,0x6a,0x71,0x34,0xa6}};
extern unsigned SyleVmxOn(syle_u64 *);
extern unsigned SyleVmxClear(syle_u64 *);
extern unsigned SyleVmxLoad(syle_u64 *);
extern unsigned SyleVmxCurrent(syle_u64 *);
extern unsigned SyleVmxOff(void);
static void set_cr4(void *ctx, syle_u64 v) { UNREFERENCED_PARAMETER(ctx); __writecr4(v); }
static unsigned on(void *ctx, syle_u64 p) { UNREFERENCED_PARAMETER(ctx); return SyleVmxOn(&p); }
static unsigned clear(void *ctx, syle_u64 p) { UNREFERENCED_PARAMETER(ctx); return SyleVmxClear(&p); }
static unsigned load(void *ctx, syle_u64 p) { UNREFERENCED_PARAMETER(ctx); return SyleVmxLoad(&p); }
static unsigned read_current(void *ctx, syle_u64 *p) { UNREFERENCED_PARAMETER(ctx); return SyleVmxCurrent(p); }
static unsigned off(void *ctx)
{
    UNREFERENCED_PARAMETER(ctx);
    return SyleVmxOff();
}
static BOOLEAN probe_requires_32bit_phys(void)
{
    int regs[4];
    unsigned intel_vmx, hypervisor;
    __cpuid(regs, 0);
    intel_vmx = regs[1] == 0x756e6547 && regs[3] == 0x49656e69 && regs[2] == 0x6c65746e;
    __cpuid(regs, 1);
    intel_vmx &= !!(regs[2] & (1u << 5));
    hypervisor = !!(regs[2] & (1u << 31));
    if (!intel_vmx || hypervisor)
        return FALSE;
    return syle_vmx_requires_32bit_phys(__readmsr(0x480)) ? TRUE : FALSE;
}
static void run_cycle(void *on_page, void *vmcs_page, struct syle_vmx_result *r)
{
    struct syle_vmx_caps c = {0};
    const struct syle_vmx_ops ops = {NULL, set_cr4, on, clear, load, read_current, off};
    PROCESSOR_NUMBER processor;
    int regs[4];
    __cpuid(regs, 0);
    c.intel_vmx = regs[1] == 0x756e6547 && regs[3] == 0x49656e69 && regs[2] == 0x6c65746e;
    __cpuid(regs, 1);
    c.intel_vmx &= !!(regs[2] & (1u << 5));
    c.hypervisor = !!(regs[2] & (1u << 31));
    c.cr0 = __readcr0(); c.cr4 = __readcr4();
    __cpuid(regs, (int)0x80000000u);
    if ((unsigned)regs[0] >= 0x80000008u) {
        __cpuid(regs, (int)0x80000008u); c.physical_bits = regs[0] & 255;
    }
    KeGetCurrentProcessorNumberEx(&processor);
    r->cpu = ((unsigned)processor.Group << 16) | processor.Number;
    if (c.intel_vmx && !c.hypervisor) {
        c.feature = __readmsr(0x3a); c.basic = __readmsr(0x480);
        c.cr0_fixed0 = __readmsr(0x486); c.cr0_fixed1 = __readmsr(0x487);
        c.cr4_fixed0 = __readmsr(0x488); c.cr4_fixed1 = __readmsr(0x489);
        *(ULONG *)on_page = *(ULONG *)vmcs_page = (ULONG)c.basic & 0x7fffffff;
    }
    syle_vmx_cycle(&c, (syle_u64)MmGetPhysicalAddress(on_page).QuadPart,
                  (syle_u64)MmGetPhysicalAddress(vmcs_page).QuadPart, &ops, r);
}
static NTSTATUS cycle(struct syle_vmx_result *r)
{
    PHYSICAL_ADDRESS low = {0}, high, boundary = {0};
    GROUP_AFFINITY target = {0}, previous;
    KIRQL old_irql;
    void *on_page, *vmcs_page;
    BOOLEAN retain_pages = FALSE;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_DEVICE_STATE;
    RtlZeroMemory(r, sizeof(*r));
    if (InterlockedCompareExchange(&vmx_quarantined, 0, 0) != 0) {
        r->abi = SYLE_HOST_ABI;
        r->step = SYLE_STEP_GATE;
        r->error = SYLE_QUARANTINED;
        return STATUS_SUCCESS;
    }
    high.QuadPart = probe_requires_32bit_phys() ? 0xffffffffll : 0x7fffffffffffffffll;
    /* Allocate before entering the pinned, nonpreemptible VMX transaction. */
    on_page = MmAllocateContiguousMemorySpecifyCache(PAGE_SIZE, low, high, boundary, MmCached);
    vmcs_page = MmAllocateContiguousMemorySpecifyCache(PAGE_SIZE, low, high, boundary, MmCached);
    if (!on_page || !vmcs_page) {
        if (on_page) MmFreeContiguousMemory(on_page);
        if (vmcs_page) MmFreeContiguousMemory(vmcs_page);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(on_page, PAGE_SIZE); RtlZeroMemory(vmcs_page, PAGE_SIZE);
    target.Group = 0; target.Mask = 1;
    /* FAST_MUTEX raises to APC_LEVEL, where group affinity takes effect. */
    ExAcquireFastMutex(&cycle_lock);
    if (InterlockedCompareExchange(&vmx_quarantined, 0, 0) != 0) {
        r->abi = SYLE_HOST_ABI;
        r->step = SYLE_STEP_GATE;
        r->error = SYLE_QUARANTINED;
        ExReleaseFastMutex(&cycle_lock);
        MmFreeContiguousMemory(vmcs_page);
        MmFreeContiguousMemory(on_page);
        return STATUS_SUCCESS;
    }
    KeSetSystemGroupAffinityThread(&target, &previous);
    old_irql = KeRaiseIrqlToDpcLevel();
    _disable();
    run_cycle(on_page, vmcs_page, r);
    _enable();
    KeLowerIrql(old_irql);
    KeRevertToUserGroupAffinityThread(&previous);
    if (r->error == SYLE_QUARANTINED) {
        InterlockedExchange(&vmx_quarantined, 1);
        retain_pages = TRUE;
    }
    ExReleaseFastMutex(&cycle_lock);
    if (!retain_pages) {
        MmFreeContiguousMemory(vmcs_page);
        MmFreeContiguousMemory(on_page);
    }
    return STATUS_SUCCESS;
}
static NTSTATUS complete(PIRP irp, NTSTATUS status, ULONG_PTR bytes)
{
    irp->IoStatus.Status = status; irp->IoStatus.Information = bytes;
    IoCompleteRequest(irp, IO_NO_INCREMENT); return status;
}
static NTSTATUS dispatch(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    NTSTATUS status;
    UNREFERENCED_PARAMETER(device);
    if (stack->MajorFunction == IRP_MJ_CREATE || stack->MajorFunction == IRP_MJ_CLOSE ||
        stack->MajorFunction == IRP_MJ_CLEANUP) return complete(irp, STATUS_SUCCESS, 0);
    if (stack->MajorFunction != IRP_MJ_DEVICE_CONTROL ||
        stack->Parameters.DeviceIoControl.IoControlCode != IOCTL_SYLE_CYCLE)
        return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    if (stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(struct syle_vmx_result))
        return complete(irp, STATUS_BUFFER_TOO_SMALL, 0);
    status = cycle((struct syle_vmx_result *)irp->AssociatedIrp.SystemBuffer);
    return complete(irp, status, NT_SUCCESS(status) ? sizeof(struct syle_vmx_result) : 0);
}
static void unload(PDRIVER_OBJECT driver)
{
    IoDeleteSymbolicLink(&link_name);
    IoDeleteDevice(driver->DeviceObject);
}
NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Device\\SyleVmx");
    UNICODE_STRING security = RTL_CONSTANT_STRING(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");
    PDEVICE_OBJECT device;
    NTSTATUS status;
    unsigned i;
    UNREFERENCED_PARAMETER(registry);
    ExInitializeFastMutex(&cycle_lock);
    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i) driver->MajorFunction[i] = dispatch;
    driver->DriverUnload = unload;
    status = IoCreateDeviceSecure(driver, 0, &name, FILE_DEVICE_UNKNOWN,
                                  FILE_DEVICE_SECURE_OPEN, FALSE, &security, &device_guid, &device);
    if (!NT_SUCCESS(status)) return status;
    status = IoCreateSymbolicLink(&link_name, &name);
    if (!NT_SUCCESS(status)) { IoDeleteDevice(device); return status; }
    device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
