#ifndef SYLE_VM_FIRMWARE_DISPATCH_H
#define SYLE_VM_FIRMWARE_DISPATCH_H
#include "bsp_exits.h"
#include "exit_dispatch.h"
#ifdef __cplusplus
extern "C" {
#endif
struct syle_exit_admission {
 bool irq_ready, disk, windows;
 bool (*read)(uint32_t,uint64_t *);
 bool (*raw_read)(uint32_t,uint64_t *);
 bool (*user_identity)(uint64_t,uint64_t);
 bool (*user32)(uint64_t,uint64_t);
 bool (*win_irq)(void);
 bool (*debug_pf)(uint64_t);
 void (*trace_text)(const char *);
 void (*trace_hex)(uint64_t);
};
bool syle_firmware_exit_admit(uint64_t,struct firmware_exit_frame *,bool *,const struct syle_exit_admission *);
bool syle_firmware_timer(const struct firmware_exit_frame *,bool (*)(uint32_t,uint64_t *),
   bool (*)(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t),
   void (*)(const char *),void (*)(uint64_t));
bool syle_firmware_instruction_admit(uint64_t,const struct firmware_exit_frame *,void (*)(const char *));
typedef bool (*syle_ap_exit_fn)(const char **);
typedef bool (*syle_bsp_exit_fn)(const struct firmware_exit_frame *);
enum vm_exit_action syle_firmware_registered(void *,void *,const struct vm_exit_info *,uint32_t,syle_bsp_exit_fn,
 syle_ap_exit_fn,enum vm_exit_action (*)(void *,const struct vm_exit_info *,syle_ap_exit_fn),
 bool (*)(uint64_t,struct firmware_exit_frame *,bool *));
void syle_firmware_exit_table(struct vm_exit_handlers *,void *,const struct vm_exit_handlers *);
struct firmware_vm;
bool syle_bsp_dispatch_receipt(struct firmware_vm *, uint64_t reason);
bool syle_firmware_bind_dispatch(struct firmware_vm *);
void syle_firmware_set_bsp_owner(const struct firmware_vm *);
bool syle_firmware_dispatch_receipt(struct vm_exit_info *,unsigned,uint64_t);
void syle_firmware_ap_begin(uint64_t *,uint32_t *);
bool syle_firmware_ap_timer(unsigned,bool (*)(uint32_t,uint64_t));
enum vm_exit_action syle_firmware_ap_registered(void *,void *,const struct vm_exit_info *,unsigned,unsigned,uint64_t,
 syle_ap_exit_fn,bool (*)(const char *,bool));
#ifdef __cplusplus
}
#endif
#endif
