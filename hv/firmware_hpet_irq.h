#ifndef FIRMWARE_HPET_IRQ_H
#define FIRMWARE_HPET_IRQ_H
#include <stdint.h>
#include <stdbool.h>

/* Timer 0 is a 32-bit edge-triggered comparator hardwired to GSI 3.
 * Count timestamps stay extended internally to handle wrap between polls. */
struct firmware_hpet_irq {
 uint64_t deadline;
 uint32_t target,period;
 bool enabled,periodic,set_value,armed;
};
static inline uint64_t hpet_next_match(uint64_t count,uint32_t target){
 uint32_t delta=target-(uint32_t)count;
 return count+(delta?delta:UINT64_C(1)<<32);
}
static inline uint32_t hpet_irq_config(const struct firmware_hpet_irq *t){
 return (3u<<9)|0x10|(t->enabled?4:0)|(t->periodic?8:0)|(t->set_value?64:0);
}
static inline void hpet_irq_set_config(struct firmware_hpet_irq *t,uint32_t value){
 t->enabled=(value&4)!=0;
 t->periodic=(value&8)!=0;
 t->set_value=t->periodic&&(value&64)!=0;
}
static inline void hpet_irq_set_match(struct firmware_hpet_irq *t,uint64_t count,uint32_t value){
 if(!t->periodic||t->set_value||!t->armed){
  t->target=value;
  t->deadline=hpet_next_match(count,value);
  t->armed=true;
 }
 if(t->periodic)t->period=value;
 t->set_value=false;
}
static inline bool hpet_irq_poll(struct firmware_hpet_irq *t,uint64_t count){
 if(!t->armed||count<t->deadline)return false;
 uint64_t step=t->periodic&&t->period?t->period:UINT64_C(1)<<32;
 t->deadline+=((count-t->deadline)/step+1)*step;
 t->target=(uint32_t)t->deadline;
 return t->enabled;
}
#endif
