#ifndef SYLE_VM_RETIRING_IO_H
#define SYLE_VM_RETIRING_IO_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct firmware_vm;
struct syle_retiring_io_ops {
 bool (*probe)(uint64_t,uint64_t,unsigned);
 bool (*reset)(uint64_t,uint64_t,unsigned);
 bool (*port)(const struct firmware_vm *,uint16_t);
 bool (*disk)(uint64_t,uint64_t,unsigned,bool);
 bool ps2;
};
bool syle_retiring_io(struct firmware_vm *,uint64_t,uint64_t,uint64_t,bool *,const struct syle_retiring_io_ops *);
bool syle_ap_disk_config(struct firmware_vm *,uint64_t *,uint64_t,uint64_t,unsigned,
                          bool (*)(struct firmware_vm *,uint64_t *,uint64_t,uint64_t,unsigned,bool),
                          bool (*)(void *,const void *),const void *);
#ifdef __cplusplus
}
#endif
#endif
