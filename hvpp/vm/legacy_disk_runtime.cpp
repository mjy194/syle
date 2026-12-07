#include "legacy_disk_runtime.hpp"
extern "C" {
#include "../../hv/arch/x86/code_segment.h"
}
namespace syle::vm_runtime {
bool ldr_disk_port(uint32_t bar, bool probe, uint8_t command, uint16_t port) noexcept {
 return bar && !probe && (command & 1u) && port >= bar && static_cast<uint32_t>(port) - bar < 64u;
}
bool ldr_disk_bar_valid(uint32_t value, uint32_t console_bar) noexcept {
 if (value == UINT32_MAX) return true;
 const uint32_t base = value & 0xffffffc0u;
 if (!base) return true;
 return !(base < 0xc000u || base > 0xdfc0u || (base < console_bar + 8u && console_bar < base + 64u));
}
bool ldr_linux_msr_supported(uint32_t id) noexcept {
 return id == 0x1a0u || id == 0x3au || id == 0x140u || (id >= 0x174u && id <= 0x176u) || id == 0x8bu ||
        id == 0xc0000100u || id == 0xc0000101u || id == 0xc0000102u || (id >= 0xc0000081u && id <= 0xc0000084u);
}
bool ldr_pit_tick(uint64_t reference, uint64_t origin, uint64_t pit_hz, uint64_t &tick_out) noexcept {
 if (reference < origin || pit_hz == 0) return false;
 const uint64_t delta = reference - origin;
 constexpr uint64_t reference_hz = 10000000u;
 const uint64_t whole = delta / reference_hz;
 const uint64_t rem = delta % reference_hz;
 // Split the multiplier so the fractional term needs no wide arithmetic.
 const uint64_t fraction = rem * (pit_hz / reference_hz) + rem * (pit_hz % reference_hz) / reference_hz;
 if (whole > (UINT64_MAX - fraction) / pit_hz) return false;
 tick_out = whole * pit_hz + fraction;
 return true;
}
uint32_t ldr_pic_route_exceptions(uint64_t bitmap, bool intercept_db) noexcept {
 return static_cast<uint32_t>(bitmap & ~UINT64_C(0xa)) | 0x40u | (intercept_db ? 2u : 0u);
}
bool ldr_pic_after_check(bool staged, unsigned source, bool allow_irq5, uint64_t *irq5_receipts) noexcept {
 if (!staged || source == 0u || source == 4u) return true;
 if (allow_irq5 && source == 5u) {
  if (!irq5_receipts) return false;
  (*irq5_receipts)++;
  return true;
 }
 return false;
}
bool ldr_cs_identity(uint64_t cs, uint64_t ar, bool win_active, bool legacy_pic_active, void *ctx,
                     bool (*vmread)(void *ctx, uint32_t field, uint64_t *value)) noexcept {
 if (!(cs & 7u)) return (ar & ~UINT64_C(0x8001)) == 0x209au;
 if (!vmread) return false;
 uint64_t base = 0, limit = 0, ss = 0, ssar = 0;
 if (win_active && x86_flat_user32_cs(cs, ar)) {
  return vmread(ctx, 0x6808, &base) && !base && vmread(ctx, 0x4802, &limit) && limit == UINT32_MAX &&
         vmread(ctx, 0x0804, &ss) && ss <= UINT16_MAX && (ss & 7u) == 3u && vmread(ctx, 0x4818, &ssar) &&
         (ssar & ~UINT64_C(1)) == 0xc0f2u && vmread(ctx, 0x680a, &base) && !base &&
         vmread(ctx, 0x4804, &limit) && limit == UINT32_MAX;
 }
 if (win_active) {
  return (cs & 7u) == 3u && (ar & ~UINT64_C(0x8001)) == 0x20fau && vmread(ctx, 0x6808, &base) && !base &&
         vmread(ctx, 0x0804, &ss) && ss && ss <= UINT16_MAX && (ss & 7u) == 3u &&
         vmread(ctx, 0x4818, &ssar) && (ssar & ~UINT64_C(0xc001)) == 0xf2u && vmread(ctx, 0x680a, &base) && !base;
 }
 return legacy_pic_active && (cs & 7u) == 3u && (ar & ~UINT64_C(1)) == 0xa0fau && vmread(ctx, 0x6808, &base) &&
        !base && vmread(ctx, 0x4802, &limit) && limit == UINT32_MAX && vmread(ctx, 0x0804, &ss) && ss &&
        ss <= UINT16_MAX && (ss & 7u) == 3u && vmread(ctx, 0x4818, &ssar) && ssar == 0xc0f3u &&
        vmread(ctx, 0x680a, &base) && !base && vmread(ctx, 0x4804, &limit) && limit == UINT32_MAX;
}
bool ldr_is_unpopulated_serial(unsigned port) noexcept {
 return (port >= 0x2f8u && port <= 0x2ffu) || (port >= 0x3e8u && port <= 0x3efu) || (port >= 0x2e8u && port <= 0x2efu);
}

bool ldr_cpu_msr(uint64_t g[15], uint64_t rip, unsigned reason, unsigned len,
                 const syle_ldr_msr_ops &ops) noexcept {
 if (!g || !ops.fetch || !ops.rd || !ops.wr)
  return false;
 uint8_t bytes[15]{};
 const size_t n = ops.fetch(rip, bytes);
 uint64_t gs = 0;
 if (len != 2u || n < 2u || bytes[0] != 0x0fu || bytes[1] != (reason == 31u ? 0x32u : 0x30u) ||
     !ops.rd(0x6810u, &gs))
  return false;
 const uint32_t id = static_cast<uint32_t>(g[2]);
 if (id == 0x1a0u) {
  constexpr uint32_t misc_enable = 0x1801u;
  uint64_t cs = 0;
  if (!ops.rd(0x0802u, &cs) || (cs & 3u))
   return false;
  if (reason == 32u && (static_cast<uint32_t>(g[0]) != misc_enable || static_cast<uint32_t>(g[3])))
   return false;
  if (!ops.wr(ops.ctx, 0x681eu, rip + len))
   return false;
  if (reason == 31u) {
   g[0] = misc_enable;
   g[3] = 0;
  }
  return true;
 }
 if (id == 0xc0000101u)
  return ops.apply_gs && ops.apply_gs(ops.ctx, g, rip, gs, reason, len);
 if (id == 0x8bu)
  return ops.apply_microcode && ops.apply_microcode(ops.ctx, g, rip, reason, len);
 uint32_t ba = 0, bb = 0, bc = 0, bd = 0, ea = 0, eb = 0, ec = 0, ed = 0;
 uint64_t fs = 0;
 if (!ops.query_cpuid || !ops.query_cpuid(ops.ctx, 1u, &ba, &bb, &bc, &bd) ||
     !ops.query_cpuid(ops.ctx, 0x80000001u, &ea, &eb, &ec, &ed) || !ops.rd(0x680eu, &fs))
  return false;
 if (id >= 0x174u && id <= 0x176u)
  return ops.apply_sysenter && ops.apply_sysenter(ops.ctx, g, rip, reason, len, bd, ed);
 if (id == 0x3au || id == 0x140u) {
  if ((bc & ((1u << 5u) | (1u << 6u))) || ba != 0x600u || (id == 0x3au && reason != 31u) ||
      (reason == 32u && (static_cast<uint32_t>(g[0]) || static_cast<uint32_t>(g[3]))))
   return false;
  if (!ops.wr(ops.ctx, 0x681eu, rip + len))
   return false;
  if (reason == 31u) {
   g[0] = (id == 0x3au) ? (ops.nested_enabled ? 5u : 1u) : 0u;
   g[3] = 0;
  }
  return true;
 }
 return ops.apply_msr_bank && ops.apply_msr_bank(ops.ctx, g, rip, reason, len, bd, ed, fs);
}

bool ldr_cpu_invlpg(const uint64_t g[15], uint64_t rip, uint64_t linear, unsigned len,
                    bool scaled_tsc, const syle_ldr_invlpg_ops &ops) noexcept {
 if (!ops.rd || !ops.wr)
  return false;
 if (rip > UINT64_MAX - len || (((rip + len) >> 47u) != 0u && ((rip + len) >> 47u) != 0x1ffffu))
  return false;
 uint64_t primary = 0, secondary = 0, eptp = 0;
 uint8_t bytes[15]{};
 size_t n = 0;
 uint64_t rsp = 0;
 if (!ops.fast_cpl0_only) {
  if (!g || !ops.fetch || !ops.decode_invlpg)
   return false;
  n = ops.fetch(rip, bytes);
  if (!ops.rd(0x681cu, &rsp))
   return false;
 }
 if (!ops.rd(0x4002u, &primary) || !(primary & 0x200u) ||
     !ops.rd(0x401eu, &secondary) || secondary != (0xc2u | (scaled_tsc ? (1u << 25u) : 0u)) ||
     !ops.rd(0x201au, &eptp) || eptp != ops.expected_eptp)
  return false;
 if (ops.fast_cpl0_only) {
  uint64_t cs = 0;
  if (!len || len > 15u || !ops.rd(0x0802u, &cs) || (cs & 3u))
   return false;
 } else {
  static constexpr unsigned rm[16] = {0, 2, 3, 1, 15, 6, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14};
  uint64_t regs[16]{};
  for (unsigned i = 0; i < 16u; ++i)
   regs[i] = (i == 4u) ? rsp : g[rm[i]];
  if (!ops.decode_invlpg(bytes, n, len, regs, linear))
   return false;
  if (ops.need_invept && (!ops.invept || !ops.invept(ops.ctx)))
   return false;
 }
 return ops.wr(ops.ctx, 0x681eu, rip + len);
}

bool ldr_managed_input(const syle_ldr_input_ops &ops) noexcept {
 if (!ops.peek || !ops.consume)
  return false;
 uint8_t byte = 0;
 if (!ops.peek(ops.ctx, &byte))
  return true;
 if (ops.legacy_pic_active) {
  if (ops.legacy_uart_busy)
   return true;
  bool accepted = false;
  if (!ops.send_legacy || !ops.send_legacy(ops.ctx, byte, &accepted) || !accepted)
   return false;
 } else {
  if (!ops.console_ready)
   return true;
  if (!ops.send_console || !ops.send_console(ops.ctx, byte))
   return false;
 }
 ops.consume(ops.ctx);
 return true;
}
}

extern "C" bool syle_ldr_disk_port(uint32_t bar, bool probe, uint8_t command, uint16_t port) {
 return syle::vm_runtime::ldr_disk_port(bar, probe, command, port);
}
extern "C" bool syle_ldr_disk_bar_valid(uint32_t value, uint32_t console_bar) {
 return syle::vm_runtime::ldr_disk_bar_valid(value, console_bar);
}
extern "C" bool syle_ldr_linux_msr_supported(uint32_t id) {
 return syle::vm_runtime::ldr_linux_msr_supported(id);
}
extern "C" bool syle_ldr_pit_tick(uint64_t reference, uint64_t origin, uint64_t pit_hz, uint64_t *tick_out) {
 return tick_out && syle::vm_runtime::ldr_pit_tick(reference, origin, pit_hz, *tick_out);
}
extern "C" uint32_t syle_ldr_pic_route_exceptions(uint64_t bitmap, bool intercept_db) {
 return syle::vm_runtime::ldr_pic_route_exceptions(bitmap, intercept_db);
}
extern "C" bool syle_ldr_pic_after_check(bool staged, unsigned source, bool allow_irq5, uint64_t *irq5_receipts) {
 return syle::vm_runtime::ldr_pic_after_check(staged, source, allow_irq5, irq5_receipts);
}
extern "C" bool syle_ldr_cs_identity(uint64_t cs, uint64_t ar, bool win_active, bool legacy_pic_active, void *ctx,
                                      bool (*vmread)(void *, uint32_t, uint64_t *)) {
 return syle::vm_runtime::ldr_cs_identity(cs, ar, win_active, legacy_pic_active, ctx, vmread);
}
extern "C" bool syle_ldr_is_unpopulated_serial(unsigned port) {
 return syle::vm_runtime::ldr_is_unpopulated_serial(port);
}
extern "C" bool syle_ldr_cpu_msr(uint64_t g[15], uint64_t rip, unsigned reason, unsigned len,
                                 const syle_ldr_msr_ops *ops) {
 return ops && syle::vm_runtime::ldr_cpu_msr(g, rip, reason, len, *ops);
}
extern "C" bool syle_ldr_cpu_invlpg(const uint64_t g[15], uint64_t rip, uint64_t linear, unsigned len,
                                    bool scaled_tsc, const syle_ldr_invlpg_ops *ops) {
 return ops && syle::vm_runtime::ldr_cpu_invlpg(g, rip, linear, len, scaled_tsc, *ops);
}
extern "C" bool syle_ldr_managed_input(const syle_ldr_input_ops *ops) {
 return ops && syle::vm_runtime::ldr_managed_input(*ops);
}
