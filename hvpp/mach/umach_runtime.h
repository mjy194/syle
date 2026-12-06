#ifndef SYLE_MACH_UMACH_RUNTIME_H
#define SYLE_MACH_UMACH_RUNTIME_H

#ifdef __cplusplus
extern "C" {
#endif

/* Internal, serialized composition owner; never replace while a bank is borrowed. */
struct firmware_vm;
extern struct firmware_vm firmware_vm;

#ifdef __cplusplus
}
#endif

#endif
