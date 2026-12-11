#include "umach_runtime.h"

extern "C" {
#include "../../hv/core/firmware_vm.h"
#include "../../hv/core/firmware_capacity.h"
#ifdef SYLE_GUEST_SMP
#include "../../hv/core/firmware_ap.h"
#endif
#ifdef SYLE_NESTED_VMX
#include "../hv/abi/nested_ops.h"
#endif

extern struct firmware_memory syle_uefi_profile_memory_bank;
extern struct firmware_vm_devices syle_uefi_profile_device_bank;
}

namespace {
#ifdef SYLE_GUEST_SMP
    constinit firmware_ap_cpu ap_bank[FW_CPU_CAPACITY - 1]{};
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
        vm.nested = syle_nested_l1_bank;
        vm.nested_engine = &syle_nested_engine_storage;
#endif
        return vm;
    }();
}
