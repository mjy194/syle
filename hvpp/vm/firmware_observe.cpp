#include "firmware_observe.hpp"
extern "C" {
#include "../../hv/arch/x86/vmx/io_instruction.h"
}
namespace syle::vm_runtime {
namespace {
inline uint8_t native_inb(uint16_t port) noexcept {
    uint8_t value = 0;
#if defined(__x86_64__) || defined(__i386__)
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
#else
    (void)port;
#endif
    return value;
}
inline void emit_text(const syle_halt_io &io, const char *t) noexcept { if (io.log_text) io.log_text(io.ctx, t); }
inline void emit_hex(const syle_halt_io &io, uint64_t v) noexcept { if (io.log_hex) io.log_hex(io.ctx, v); }
}  // namespace
bool halt_dispatch(fhl_state &halt, firmware_memory &memory, const syle_halt_io &io, uint64_t apic_reference,
                   uint64_t pending, uint64_t in_service, uint64_t deadline_bus) noexcept {
    if (!io.vmread || !io.vmwrite) return false;
    fhl_trace t{};
    const fat_result r = fhl_handle(&halt, &memory, true, io.hlt_supported, io.ctx, io.vmread, io.vmwrite, &t);
    emit_text(io, "OVMF.HLT completion result="); emit_hex(io, static_cast<uint64_t>(static_cast<int64_t>(r)));
    emit_text(io, " rip="); emit_hex(io, t.rip); emit_text(io, " flags="); emit_hex(io, t.flags);
    emit_text(io, " blocking="); emit_hex(io, t.blocking); emit_text(io, " activity_before="); emit_hex(io, t.activity);
    emit_text(io, " opcode="); emit_hex(io, t.opcode); emit_text(io, " available="); emit_hex(io, t.available);
    emit_text(io, " resume_rip="); emit_hex(io, halt.resume_rip); emit_text(io, " halted="); emit_hex(io, halt.halted);
    emit_text(io, " completed="); emit_hex(io, halt.completed); emit_text(io, " failed="); emit_hex(io, halt.failed);
    emit_text(io, " reference="); emit_hex(io, apic_reference); emit_text(io, " pending="); emit_hex(io, pending);
    emit_text(io, " ISR="); emit_hex(io, in_service); emit_text(io, " deadline="); emit_hex(io, deadline_bus);
    emit_text(io, " no_synthetic_clock_or_IRQ\n");
    if (r == FAT_FATAL && io.on_fatal) io.on_fatal(io.ctx);
    return r == FAT_COMMITTED;
}
bool halt_entry_check(const fhl_state &halt, void *ctx,
                      bool (*vmread)(void *ctx, uint32_t field, uint64_t *value)) noexcept {
    if (halt.failed) return false;
    if (!halt.halted) return true;
    if (!vmread) return false;
    uint64_t activity = 0, rip = 0, flags = 0, block = 0;
    return vmread(ctx, 0x4826, &activity) && activity == 1 && vmread(ctx, 0x681e, &rip) &&
           rip == halt.resume_rip && vmread(ctx, 0x6820, &flags) && flags == halt.halt_flags &&
           vmread(ctx, 0x4824, &block) && block == 0;
}
bool halt_after_entry(fhl_state &halt, bool proven, bool staged, bool accounted, const syle_halt_io &io) noexcept {
    if (!io.vmread || !io.vmwrite) return false;
    fhl_trace t{};
    const fat_result r = fhl_after(&halt, true, proven, staged, accounted, io.ctx, io.vmread, io.vmwrite, &t);
    emit_text(io, "OVMF.HLT after_entry result="); emit_hex(io, static_cast<uint64_t>(static_cast<int64_t>(r)));
    emit_text(io, " injected="); emit_hex(io, staged); emit_text(io, " receipt_verified="); emit_hex(io, accounted);
    emit_text(io, " reason="); emit_hex(io, t.reason); emit_text(io, " rip="); emit_hex(io, t.rip);
    emit_text(io, " activity_exit="); emit_hex(io, t.activity); emit_text(io, " halted="); emit_hex(io, halt.halted);
    emit_text(io, " idle_exits="); emit_hex(io, halt.idle_exits); emit_text(io, " wakeups="); emit_hex(io, halt.wakeups);
    emit_text(io, " failed="); emit_hex(io, halt.failed); emit_text(io, "\n");
    if (r != FAT_COMMITTED && io.on_fatal) io.on_fatal(io.ctx);
    return r == FAT_COMMITTED;
}
unsigned console_matches(const uint8_t *output, unsigned count, const char *word) noexcept {
    if (!output || !word) return 0;
    unsigned n = 0; while (word[n]) n++;
    unsigned m = 0;
    for (unsigned i = 0; i + n <= count; i++) {
        unsigned j = 0; while (j < n && output[i + j] == static_cast<uint8_t>(word[j])) j++;
        if (j == n) m++;
    }
    return m;
}
bool console_dispatch(fcon_state &console, uint64_t gpr[15], uint64_t rip, uint64_t q, unsigned len,
                      const syle_console_io &io, bool &emitted, uint8_t &byte) noexcept {
    if (!io.io_fetch || !io.vmwrite) return false;
    uint8_t b[15]{};
    const size_t avail = io.io_fetch(io.ctx, rip, b);
    emitted = false; byte = 0;
    return fcon_io(&console, gpr, rip, q, len, b, avail, io.ctx, io.vmwrite, &emitted, &byte);
}
bool console_cpu_config(fcon_state &console, uint32_t pci_address, uint64_t gpr[15], uint64_t rip, uint64_t q,
                        unsigned len, const syle_console_io &io) noexcept {
    if (!io.io_fetch || !io.vmwrite) return false;
    uint8_t b[15]{};
    const unsigned avail = static_cast<unsigned>(io.io_fetch(io.ctx, rip, b));
    if (!vmx_scalar_io_encoding(q, len, b, avail) ||
        ((q & 64u) == 0 && static_cast<uint16_t>(gpr[3]) != static_cast<uint16_t>(q >> 16))) return false;
    const unsigned size = static_cast<unsigned>(q & 7u);
    const unsigned width = size == 3u ? 4u : size == 1u ? 2u : 1u;
    const unsigned off = (pci_address & 252u) + static_cast<unsigned>((q >> 16) & 3u);
    return fcon_config_commit(&console, off, width, (q & 8u) != 0, &gpr[0], rip, len, io.ctx, io.vmwrite);
}
bool console_poll(fcon_state &console, void *io_ctx, uint8_t (*inb)(void *ctx, uint16_t port)) noexcept {
    if (!console.command || console.failed || console.uart.rc || (console.uart.mcr & 16u)) return !console.failed;
    const uint8_t st = inb ? inb(io_ctx, 0x3fd) : native_inb(0x3fd);
    if (st == 255u || (st & 0x1eu)) return false;
    if (st & 1u) return fcon_receive(&console, inb ? inb(io_ctx, 0x3f8) : native_inb(0x3f8));
    return true;
}
}  // namespace syle::vm_runtime
extern "C" {
bool syle_halt_dispatch(struct fhl_state *h, struct firmware_memory *m, const struct syle_halt_io *io,
                        uint64_t ref, uint64_t pend, uint64_t isr, uint64_t dl) {
    return h && m && io && syle::vm_runtime::halt_dispatch(*h, *m, *io, ref, pend, isr, dl);
}
bool syle_halt_entry_check(const struct fhl_state *h, void *ctx, bool (*rd)(void *, uint32_t, uint64_t *)) {
    return h && syle::vm_runtime::halt_entry_check(*h, ctx, rd);
}
bool syle_halt_after_entry(struct fhl_state *h, bool p, bool s, bool a, const struct syle_halt_io *io) {
    return h && io && syle::vm_runtime::halt_after_entry(*h, p, s, a, *io);
}
unsigned syle_console_matches(const uint8_t *o, unsigned c, const char *w) {
    return syle::vm_runtime::console_matches(o, c, w);
}
bool syle_console_dispatch(struct fcon_state *c, uint64_t g[15], uint64_t rip, uint64_t q, unsigned len,
                           const struct syle_console_io *io, bool *em, uint8_t *b) {
    return c && g && io && em && b && syle::vm_runtime::console_dispatch(*c, g, rip, q, len, *io, *em, *b);
}
bool syle_console_cpu_config(struct fcon_state *c, uint32_t pa, uint64_t g[15], uint64_t rip, uint64_t q,
                             unsigned len, const struct syle_console_io *io) {
    return c && g && io && syle::vm_runtime::console_cpu_config(*c, pa, g, rip, q, len, *io);
}
bool syle_console_poll(struct fcon_state *c, void *ctx, uint8_t (*inb)(void *, uint16_t)) {
    return c && syle::vm_runtime::console_poll(*c, ctx, inb);
}
}
