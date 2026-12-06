#ifndef SYLE_VM_LEGACY_ADAPTERS_H
#define SYLE_VM_LEGACY_ADAPTERS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct firmware_vcpu_execution;
struct vm_device_state;
struct lpd_domain;
struct lei_snapshot;
struct firmware_memory;
struct syle_pic_io {
    bool (*identity)(void);
    bool (*snapshot)(struct lei_snapshot *, uint32_t *);
    bool (*rd)(uint32_t, uint64_t *);
    bool (*read_field)(void *, uint32_t, uint64_t *);
    bool (*write)(void *, uint32_t, uint64_t);
    void (*log)(const char *);
};
struct syle_uart_io {
    void *ctx;
    size_t (*fetch)(void *, uint64_t, uint8_t *);
    bool (*rd)(uint32_t, uint64_t *);
    bool (*write)(void *, uint32_t, uint64_t);
    void (*output)(uint8_t);
};
bool syle_pic_route(struct firmware_vcpu_execution *, struct vm_device_state *, const struct syle_pic_io *, uint64_t, bool);
bool syle_pic_entry_ok(const struct firmware_vcpu_execution *, const struct vm_device_state *, uint64_t);
bool syle_pic_before(struct firmware_vcpu_execution *, struct vm_device_state *, const struct syle_pic_io *, bool *, bool);
bool syle_pic_after(struct firmware_vcpu_execution *, struct vm_device_state *, const struct syle_pic_io *, bool, uint32_t, uint32_t, bool *, bool);
bool syle_uart_outs(struct firmware_memory *, struct lpd_domain *, const struct syle_uart_io *, uint64_t *, uint64_t, uint64_t, unsigned);
bool syle_uart_io(struct firmware_memory *, struct lpd_domain *, const struct syle_uart_io *, uint64_t *, uint64_t, uint64_t, unsigned);
#ifdef __cplusplus
}
#endif
#endif
