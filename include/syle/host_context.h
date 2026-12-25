#ifndef SYLE_HOST_CONTEXT_H
#define SYLE_HOST_CONTEXT_H
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct host_selectors { uint16_t ds, es, ss; };
/* Caller-owned save area. Zero initialize before entering; keep one owner of
 * the active scope and do not modify its fields. Returning a scope transfers
 * that ownership to the caller. Fields are maintained exclusively by the host. */
struct host_context {
    uint64_t caller_root, kernel_root;
    struct host_selectors selectors;
    bool entered;
};
/* Trusted, pinned BSP kernel caller with interrupts disabled. Both roots
 * already map the service code, caller code, stack and save area identically.
 * Enter selects the established supervisor root and kernel data selectors.
 * Do not access user pointers inside this scope. Leave verifies that context
 * before restoring the exact caller root/selectors. This is not a scheduler,
 * allocation service, privilege transition or arbitrary address-space API.
 * False from leave requires fail-stop; the save area remains entered/owned. */
bool host_context_enter(struct host_context *);
bool host_context_leave(struct host_context *);

#ifdef __cplusplus
}
#endif
#endif
