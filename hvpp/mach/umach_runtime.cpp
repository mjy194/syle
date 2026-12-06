#include "umach_runtime.h"

extern "C" {
#include "../../hv/core/firmware_vm.h"
#include "../../hv/core/firmware_capacity.h"
#ifdef SYLE_GUEST_SMP
#include "../../hv/core/firmware_ap.h"
#endif
#ifdef SYLE_NESTED_VMX
#include "../hv/vmx/nested/vmx_nested_context.h"
#include "../hv/vmx/nested/vmx_nested_engine.h"
#endif

extern struct firmware_memory syle_uefi_profile_memory_bank;
extern struct firmware_vm_devices syle_uefi_profile_device_bank;
}

namespace {
#ifdef SYLE_GUEST_SMP
    constinit firmware_ap_cpu ap_bank[FW_CPU_CAPACITY - 1]{};
#endif
#ifdef SYLE_NESTED_VMX
    constinit nested_l1_context nested_bank[NESTED_L1_CPUS]{};
    constinit vmx_nested_engine nested_engine{};
#endif
}

extern "C" {
    constinit struct firmware_vm firmware_vm = []() constexpr {
        struct firmware_vm vm{};
        vm.memory = &syle_uefi_profile_memory_bank;
        vm.devices = &syle_uefi_profile_device_bank;
#ifdef SYLE_GUEST_SMP
        vm.aps = ap_bank;
#endif
#ifdef SYLE_NESTED_VMX
        vm.nested = nested_bank;
        vm.nested_engine = &nested_engine;
#endif
        return vm;
    }();
}
