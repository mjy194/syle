#include "uart_runtime_io.h"
#include "uart_model_io.h"
#include "../devices/uart/runtime_internal.h"
enum lurt_result lurt_guest_io(struct linux_uart_runtime*c,uint64_t g[15],uint64_t rip,unsigned cpl,uint64_t reason,uint64_t q,unsigned len,void*x,bool(*write)(void*,uint32_t,uint64_t)){
 if(!lurt_begin(c))return LURT_REJECTED;
 bool irq;
 if(!lumio_apply(&c->uart,g,rip,cpl,reason,q,len,x,write,&irq))return lurt_reject(c);
 return lurt_sync(c);
}
