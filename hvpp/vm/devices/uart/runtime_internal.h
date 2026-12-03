#ifndef SYLE_UART_RUNTIME_INTERNAL_H
#define SYLE_UART_RUNTIME_INTERNAL_H
#include "runtime.h"

/* Shared serial callback guard; not a cross-CPU lock or public device API. */
static inline bool lurt_begin(struct linux_uart_runtime *c) {
    if (!c || !c->ready || !c->sync_irq || c->busy)
        return false;
    c->busy = true;
    return true;
}

static inline enum lurt_result lurt_reject(struct linux_uart_runtime *c) {
    c->busy = false;
    return LURT_REJECTED;
}

static inline enum lurt_result lurt_sync(struct linux_uart_runtime *c) {
    c->irq_dirty = true;
    bool ok = c->sync_irq(c->irq_context, 4, linux_uart_irq_level(&c->uart));
    c->irq_dirty = !ok;
    c->busy = false;
    return ok ? LURT_COMMITTED : LURT_IRQ_PENDING;
}
#endif
