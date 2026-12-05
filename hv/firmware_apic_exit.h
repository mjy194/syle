#ifndef SYLE_FIRMWARE_APIC_EXIT_H
#define SYLE_FIRMWARE_APIC_EXIT_H
#include <stdint.h>
struct fat_exit {
 uint64_t rip,rsp,qualification,linear,physical,ds_base,es_base,ss_base;
 uint64_t rflags,blocking,pending_debug,dr7;
 uint32_t reason,vectoring,entry_event;
};
#endif
