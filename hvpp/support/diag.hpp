#pragma once
#include "diag_types.h"

namespace syle::diag {
    // One serialized firmware coordinator; sinks outlive the configuration.
    void bind(syle_diag_sink sink, bool capture_console) noexcept;
    void set_perf(syle_diag_perf_ops ops, bool enabled) noexcept;
    void reset() noexcept;
    bool start() noexcept;
    bool defer() noexcept;
    bool ok() noexcept;
    void finish() noexcept;
    void dump_fail() noexcept;
    void direct() noexcept;
    void retire() noexcept;
    void quiet(bool value) noexcept;
    bool quiet() noexcept;
    void text(const char *s) noexcept;
    void hex(uint64_t value) noexcept;
    syle_diag_receipt receipt() noexcept;
    void console_byte(uint8_t byte, void (*emit)(uint8_t)) noexcept;
    const uint8_t *console_data() noexcept;
    unsigned console_count() noexcept;
    void on_exit(bool &seen, const char *label, uint64_t rip) noexcept;
    void on_exit(syle_diag_first kind, uint64_t rip) noexcept;
    void on_stage(const char *stage) noexcept;
    void on_irq(syle_diag_irq_kind kind, const char *label, unsigned vector, unsigned source,
                uint64_t rip, unsigned tpr) noexcept;
    bool on_disp(const syle_diag_poll_view &view) noexcept;
    void set_branch(const char *branch) noexcept;
    void nested_run() noexcept;
    void begin_perf() noexcept;
    bool poll(const syle_diag_poll_view &view, syle_diag_watch_snapshot snapshot) noexcept;
}
