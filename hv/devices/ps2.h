#ifndef SYLE_HV_PS2_H
#define SYLE_HV_PS2_H
#include <stdbool.h>
#include <stdint.h>
/* One VM's virtual controller/auxiliary state. Physical input and IRQ routing
 * are supplied by the runtime adapter. Serialize access across vCPUs. */
struct ps2_controller_state {
 uint8_t mode,pending,reply,reply_status,output;
 uint8_t aux[8],aux_at,aux_count,parameter,rate,resolution,buttons;
 bool streaming,remote,scaled,initialized;
 uint64_t last_poll;
 uint64_t key_ready,key_reads,last_key_ref;
 bool key_pending;
};
static inline void ps2_controller_reset(struct ps2_controller_state *state){
 *state=(struct ps2_controller_state){.mode=0x30,.output=3,.rate=100,.resolution=2};
}
#endif
