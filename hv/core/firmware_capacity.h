#ifndef SYLE_FIRMWARE_CAPACITY_H
#define SYLE_FIRMWARE_CAPACITY_H
#include "../../include/syle/guest_control.h"
#include "../../include/syle/host_cpu.h"
#ifndef SYLE_M2_VCPU_COUNT
#define SYLE_M2_VCPU_COUNT 1
#endif
#ifdef SYLE_M2_RUNTIME_SMP
#define FW_CPU_CAPACITY SYLE_GUEST_MAX_VCPUS
#elif defined(SYLE_M2_WINDOWS) && defined(SYLE_M2_HOST_PARALLEL)
#define FW_CPU_CAPACITY (1u+HOST_AP_LIMIT)
#else
#define FW_CPU_CAPACITY SYLE_M2_VCPU_COUNT
#endif
#endif
