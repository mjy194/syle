#ifndef SYLE_PLATFORM_CONTROL_H
#define SYLE_PLATFORM_CONTROL_H
#include <stdbool.h>
#include <stdint.h>

/* Shared by a VM's vCPUs under caller-owned serialization. Rebuilding the
 * stopped VM clears these latches; stopping execution alone does not. */
struct firmware_platform_control {
    uint8_t cf9, cfb;
    bool reboot, failed, busy;
};
struct platform_control_ops {
    void *context;
    bool (*drain)(void *); /* Optional: wait for outstanding device requests. */
    bool (*flush)(void *);
    bool (*retire)(void *);
};
static inline bool platform_control_available(struct firmware_platform_control *s) {
    if (!s) return false;
    if (s->busy) { s->failed = true; return false; }
    return !s->failed;
}
/* One already-decoded byte I/O access. The caller proves instruction/mode
 * admission and supplies retirement for its selected vCPU. No VMCS, storage
 * binding or guest register layout is part of the platform model.
 *
 * CFB is a Type-1-only mechanism probe latch, separate from CF8. The 0x64
 * interface here handles reset only, not the full keyboard controller.
 * External effects cannot be rolled back. Failure or callback reentry poisons
 * the state and forbids replay; register/latch publication happens last. */
static inline bool platform_control_io(struct firmware_platform_control *s,
    uint16_t port, bool input, uint64_t *rax, const struct platform_control_ops *ops) {
    if (!platform_control_available(s)) return false;
    if (!rax || !ops || !ops->retire) return false;
    if (port != 0xcf9 && port != 0xcfb && port != 0x64) return false;
    struct firmware_platform_control next = *s;
    uint64_t result = *rax;
    bool reset = false;
    if (input) {
        uint8_t byte = port == 0xcf9 ? s->cf9 : port == 0xcfb ? s->cfb : 0;
        result = (result & ~UINT64_C(255)) | byte;
    } else {
        uint8_t value = result;
        if (port == 0xcfb) {
            if (value > 1) return false;
            next.cfb = value;
        } else {
            if (port == 0x64 && value != 0xfe) return false;
            if (port == 0xcf9) next.cf9 = value & 0x0e;
            reset = port == 0x64 || (value & 4);
        }
    }
    if (reset && !ops->flush) return false;
    s->busy = true;
    if (reset) {
        if (ops->drain && (!ops->drain(ops->context) || s->failed || !s->busy)) goto failed;
        if (!ops->flush(ops->context) || s->failed || !s->busy) goto failed;
        next.reboot = true;
    }
    if (!ops->retire(ops->context) || s->failed || !s->busy) goto failed;
    *s = next;
    *rax = result;
    return true;
failed:
    s->failed = true;
    s->busy = false;
    return false;
}
#endif
