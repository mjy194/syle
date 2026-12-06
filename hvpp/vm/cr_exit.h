#ifndef SYLE_VM_CR_EXIT_H
#define SYLE_VM_CR_EXIT_H
#include "bsp_exits.h"
#include "../../hv/firmware_cpu_mode.h"
#ifdef __cplusplus
extern "C" {
#endif
struct syle_cr_ops {
    bool windows, native_paging, irq_ready, irq_in_service, irq_pending;
    uint64_t cr0_fixed0, cr4_fixed1, host_edx;
    bool (*cr8)(uint64_t,uint64_t,unsigned,uint64_t,uint64_t,uint64_t,uint32_t);
    bool (*encoding)(uint64_t,uint64_t,unsigned);
    bool (*reg_read)(unsigned,uint64_t *);
    bool (*reg_write)(unsigned,uint64_t);
    bool (*identity)(void);
    bool (*boot_encoding)(uint64_t,unsigned,const uint8_t *,size_t);
    size_t (*fetch)(uint64_t,uint8_t *);
    void (*diag)(uint64_t);
    bool (*read)(uint32_t,uint64_t *);
    bool (*write)(uint32_t,uint64_t);
    bool (*commit_failed)(void);
    bool (*mode_write)(const struct cpu_control_state *,enum fcm_register,uint64_t,struct cpu_control_state *);
    bool (*commit)(const struct cpu_control_state *);
    uint64_t (*next_ip)(uint64_t,uint64_t,uint64_t);
    void (*trace_text)(const char *);
    void (*trace_hex)(uint64_t);
};
bool syle_cr_exit(struct cpu_control_state *,const struct firmware_exit_frame *,const struct syle_cr_ops *);
#ifdef __cplusplus
}
#endif
#endif
