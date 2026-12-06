#ifndef SYLE_MACH_FIRMWARE_START_H
#define SYLE_MACH_FIRMWARE_START_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct firmware_vm;
struct firmware_memory;
struct frfb_state;
struct syle_firmware_start_io {
 bool power_menu, boot_perf, restart_host, runtime_smp;
 unsigned vcpu_count;
 bool *mouse_down;
 bool (*safe)(void);
 void (*log)(const char *);
 void (*hex)(uint64_t);
 int (*failed)(struct firmware_vm *,unsigned);
 bool (*service)(struct firmware_vm *);
 bool (*busy)(const struct firmware_vm *);
 bool (*quiesce_restart)(void);
 void (*display_revoke)(void);
 void (*output_mode)(unsigned);
 void (*usb_commands)(void);
 void (*poll)(void);
 uint8_t (*ps2_in)(uint16_t);
 bool (*ps2_out)(uint16_t,uint8_t);
 void (*reboot_host)(void);
 unsigned (*halted_aps)(const struct firmware_vm *,unsigned);
 bool (*display)(struct firmware_memory *,const struct frfb_state *,uint64_t,bool);
};
struct syle_firmware_start_state {
 bool closing_s5, logging_poweroff, resume_pending_s5;
 uint64_t generation, resume_pending_hash;
};
int syle_firmware_start(struct firmware_vm *,struct syle_firmware_start_state *,
                        const struct syle_firmware_start_io *,bool *);
bool syle_firmware_quiesce(struct firmware_vm *,void (*)(bool),
                          bool (*)(struct firmware_memory *,const struct frfb_state *,uint64_t,bool));
bool syle_firmware_flush(struct firmware_vm *);
bool syle_firmware_unbind_devices(struct firmware_vm *,bool (*)(void),
                                  void (*)(struct firmware_vm *));
#ifdef __cplusplus
}
#endif
#endif
