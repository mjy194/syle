#include "host_context_model.h"
#include "../include/syle/host_memory.h"

static uint64_t root(void *unused) {
    (void)unused;
    uint64_t value;
    __asm__ volatile("mov %%cr3,%0" : "=r"(value));
    return value;
}
static void set_root(void *unused, uint64_t value) {
    (void)unused;
    __asm__ volatile("mov %0,%%cr3" :: "r"(value) : "memory");
}
static struct host_selectors selectors(void *unused) {
    (void)unused;
    struct host_selectors value;
    __asm__ volatile("mov %%ds,%0;mov %%es,%1;mov %%ss,%2"
        : "=r"(value.ds), "=r"(value.es), "=r"(value.ss));
    return value;
}
static void set_selectors(void *unused, struct host_selectors value) {
    (void)unused;
    __asm__ volatile("mov %0,%%ds;mov %1,%%es;mov %2,%%ss"
        :: "r"(value.ds), "r"(value.es), "r"(value.ss) : "memory");
}
static const struct mhc_ops operations = {0, root, set_root, selectors, set_selectors};
bool host_context_enter(struct host_context *saved) {
    return mhc_enter(saved, &operations, paging_root());
}
bool host_context_leave(struct host_context *saved) {
    return mhc_leave(saved, &operations);
}
