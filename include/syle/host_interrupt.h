#ifndef SYLE_HOST_INTERRUPT_H
#define SYLE_HOST_INTERRUPT_H
#ifdef __cplusplus
extern "C" {
#endif


/* Install a raw x86-64 interrupt ENTRY STUB in the kernel's BSP IDT after
 * exception initialization. This is not an ordinary C callback: the stub
 * preserves the interrupted register state and returns with IRETQ. It owns
 * interrupt-controller acknowledgement and any required stack alignment.
 *
 * Caller reserves vector 32..255, excludes delivery while changing the gate,
 * and keeps the stub/code resident. This does not allocate a vector, route an
 * IRQ, update AP-private IDTs, or provide an unregister/drain operation.
 * Existing implementation ignores invalid vectors and null handlers.
 * Any called C code obeys the kernel general-register-only/no-red-zone ABI. */
void exceptions_set_irq(unsigned vector, void (*handler)(void));
#ifdef __cplusplus
}
#endif
#endif
