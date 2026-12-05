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
