#ifndef SYLE_VCPU_UART_RUNTIME_IO_H
#define SYLE_VCPU_UART_RUNTIME_IO_H
#include "../devices/uart/runtime.h"
/* Execution adapter for standalone UART runtime. REJECTED forbids resume
 * after a VMCS write attempt; nonnegative results must not be replayed. */
enum lurt_result lurt_guest_io(struct linux_uart_runtime*,uint64_t gpr[15],uint64_t rip,unsigned cpl,uint64_t reason,uint64_t qualification,unsigned len,void*,bool(*vmwrite)(void*,uint32_t,uint64_t));
#endif
