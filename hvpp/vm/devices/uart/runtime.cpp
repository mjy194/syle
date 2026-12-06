#include "runtime.h"
#include "runtime_internal.h"
bool lurt_init(struct linux_uart_runtime*c,void*x,bool(*fn)(void*,unsigned,bool)){
 if(!c||!fn)return false;
 *c=linux_uart_runtime{};c->irq_context=x;c->sync_irq=fn;c->irq_dirty=true;c->ready=true;linux_uart_init(&c->uart);return true;
}
enum lurt_result lurt_retry_irq(struct linux_uart_runtime*c){if(!lurt_begin(c))return LURT_REJECTED;return lurt_sync(c);}
enum lurt_result lurt_receive(struct linux_uart_runtime*c,uint8_t b,bool*accepted){
 if(!accepted||!lurt_begin(c))return LURT_REJECTED;
 if(!linux_uart_receive(&c->uart,b,accepted))return lurt_reject(c);
 return lurt_sync(c);
}
enum lurt_result lurt_tick(struct linux_uart_runtime*c,unsigned n){
 if(!lurt_begin(c))return LURT_REJECTED;
 if(!linux_uart_tick(&c->uart,n))return lurt_reject(c);
 return lurt_sync(c);
}
enum lurt_result lurt_modem(struct linux_uart_runtime*c,uint8_t b){
 if(!lurt_begin(c))return LURT_REJECTED;
 if(!linux_uart_modem_input(&c->uart,b))return lurt_reject(c);
 return lurt_sync(c);
}
enum lurt_result lurt_pop_tx(struct linux_uart_runtime*c,bool*available,uint8_t*byte){
 if(!available||!byte||!lurt_begin(c))return LURT_REJECTED;
 struct linux_uart next=c->uart;uint8_t value=0;
 if(!linux_uart_access(&next,3,false,&value))return lurt_reject(c);
 value=0;bool have=next.tc!=0;
 if(have&&!linux_uart_drain(&next,&value))return lurt_reject(c);
 c->uart=next;*available=have;*byte=value;return lurt_sync(c);
}
