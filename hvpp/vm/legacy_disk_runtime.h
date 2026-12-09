#ifndef SYLE_VM_LEGACY_DISK_RUNTIME_H
#define SYLE_VM_LEGACY_DISK_RUNTIME_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C++" {
extern "C" {
#endif
bool syle_ldr_disk_port(uint32_t bar, bool probe, uint8_t command, uint16_t port);
bool syle_ldr_disk_bar_valid(uint32_t value, uint32_t console_bar);
bool syle_ldr_linux_msr_supported(uint32_t id);
bool syle_ldr_pit_tick(uint64_t reference, uint64_t origin, uint64_t pit_hz, uint64_t *tick_out);
uint32_t syle_ldr_pic_route_exceptions(uint64_t bitmap, bool intercept_db);
bool syle_ldr_pic_after_check(bool staged, unsigned source, bool allow_irq5, uint64_t *irq5_receipts);
bool syle_ldr_cs_identity(uint64_t cs, uint64_t ar, bool win_active, bool legacy_pic_active, void *ctx,
                          bool (*vmread)(void *ctx, uint32_t field, uint64_t *value));
bool syle_ldr_is_unpopulated_serial(unsigned port);

struct syle_ldr_msr_ops {
    void *ctx;
    bool nested_enabled;
    size_t (*fetch)(uint64_t, uint8_t[15]);
    bool (*rd)(uint32_t, uint64_t *);
    bool (*wr)(void *, uint32_t, uint64_t);
    bool (*apply_gs)(void *, uint64_t[15], uint64_t, uint64_t, unsigned, unsigned);
    bool (*apply_microcode)(void *, uint64_t[15], uint64_t, unsigned, unsigned);
    bool (*query_cpuid)(void *, uint32_t, uint32_t *, uint32_t *, uint32_t *, uint32_t *);
    bool (*apply_sysenter)(void *, uint64_t[15], uint64_t, unsigned, unsigned, uint32_t, uint32_t);
    bool (*apply_msr_bank)(void *, uint64_t[15], uint64_t, unsigned, unsigned, uint32_t, uint32_t, uint64_t);
};
bool syle_ldr_cpu_msr(uint64_t g[15], uint64_t rip, unsigned reason, unsigned len,
                      const struct syle_ldr_msr_ops *ops);

struct syle_ldr_invlpg_ops {
    void *ctx;
    uint64_t expected_eptp;
    bool fast_cpl0_only;
    bool need_invept;
    size_t (*fetch)(uint64_t, uint8_t[15]);
    bool (*rd)(uint32_t, uint64_t *);
    bool (*wr)(void *, uint32_t, uint64_t);
    bool (*decode_invlpg)(const uint8_t *, size_t, unsigned, const uint64_t[16], uint64_t);
    bool (*invept)(void *);
};
bool syle_ldr_cpu_invlpg(const uint64_t g[15], uint64_t rip, uint64_t linear, unsigned len,
                         bool scaled_tsc, const struct syle_ldr_invlpg_ops *ops);

struct syle_ldr_input_ops {
    void *ctx;
    bool legacy_pic_active;
    bool legacy_uart_busy;
    bool console_ready;
    bool (*peek)(void *ctx, uint8_t *byte_out);
    bool (*send_legacy)(void *ctx, uint8_t byte, bool *accepted);
    bool (*send_console)(void *ctx, uint8_t byte);
    void (*consume)(void *ctx);
};
bool syle_ldr_managed_input(const struct syle_ldr_input_ops *ops);
#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
namespace syle::vm_runtime {
bool ldr_disk_port(uint32_t bar, bool probe, uint8_t command, uint16_t port) noexcept;
bool ldr_disk_bar_valid(uint32_t value, uint32_t console_bar) noexcept;
bool ldr_linux_msr_supported(uint32_t id) noexcept;
bool ldr_pit_tick(uint64_t reference, uint64_t origin, uint64_t pit_hz, uint64_t &tick_out) noexcept;
uint32_t ldr_pic_route_exceptions(uint64_t bitmap, bool intercept_db) noexcept;
bool ldr_pic_after_check(bool staged, unsigned source, bool allow_irq5, uint64_t *irq5_receipts) noexcept;
bool ldr_cs_identity(uint64_t cs, uint64_t ar, bool win_active, bool legacy_pic_active, void *ctx,
                     bool (*vmread)(void *ctx, uint32_t field, uint64_t *value)) noexcept;
bool ldr_is_unpopulated_serial(unsigned port) noexcept;
bool ldr_cpu_msr(uint64_t g[15], uint64_t rip, unsigned reason, unsigned len,
                 const syle_ldr_msr_ops &ops) noexcept;
bool ldr_cpu_invlpg(const uint64_t g[15], uint64_t rip, uint64_t linear, unsigned len,
                    bool scaled_tsc, const syle_ldr_invlpg_ops &ops) noexcept;
bool ldr_managed_input(const syle_ldr_input_ops &ops) noexcept;
}
}
#endif /* __cplusplus */

#endif
