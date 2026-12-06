#ifndef SYLE_VM_DISK_EXIT_ADAPTER_H
#define SYLE_VM_DISK_EXIT_ADAPTER_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct firmware_vm;
struct syle_disk_exit_ops {
    bool writable, perf;
    size_t (*fetch)(struct firmware_vm *,uint64_t,uint8_t *);
    bool (*observe)(void);
    bool (*read)(void *,uint32_t,uint64_t *);
    bool (*write)(void *,uint32_t,uint64_t);
    bool (*drain)(struct firmware_vm *);
    bool (*irq)(struct firmware_vm *,bool);
    uint64_t (*clock)(void);
    bool (*config)(void *,unsigned,unsigned,bool,uint32_t *);
    bool (*pio)(void *,uint16_t,unsigned,bool,uint32_t *);
};
bool syle_disk_port(const struct firmware_vm *,uint16_t,bool);
bool syle_disk_cpu_io(struct firmware_vm *,uint64_t *,uint64_t,uint64_t,unsigned,bool,const struct syle_disk_exit_ops *);
#ifdef __cplusplus
}
#endif
#endif
