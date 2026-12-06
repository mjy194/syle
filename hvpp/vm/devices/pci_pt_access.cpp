#include "pci_pt_access.hpp"
#include "../../support/diag_abi.h"
extern "C" {
#include "../../../hv/arch/x86/vmx/io_instruction.h"
#include "../../../hv/firmware_apic_exit.h"
#include "../../../hv/firmware_mmio_memory.h"
#include "../../../hv/guest_mmio_mov.h"
#include "../../../hv/guest_mmio_string.h"
#include "../../../include/syle/host_log.h"
}
namespace syle::pci_pt {
namespace {
inline void lt(const syle_pci_pt_access_io &, const char *t) noexcept { log_text(t); }
inline void lh(const syle_pci_pt_access_io &, uint64_t v) noexcept { log_hex(v); }
inline bool validate_mmio(const syle_pci_pt_access_io &io, const fmm_memory &m, uint64_t linear, unsigned width,
                          bool write, const fat_exit &e, uint64_t page) noexcept {
 if (io.allow_string_mmio)
  return fmm_device_access(&m, linear, width, write, e.reason, e.qualification, e.linear, e.physical, e.vectoring, page);
 return fmm_validate(&m, linear, width, write, e.reason, e.qualification, e.linear, e.physical, e.vectoring, page, 4096);
}
void log_walk(const fmm_memory &m, uint64_t addr, const char *path, const syle_pci_pt_access_io &io) noexcept {
 if (!io.walk_phys_page_mask || !m.memory) return;
 uint64_t tbl = m.cr3 & io.walk_phys_page_mask;
 for (unsigned lvl = 0; lvl < 4u; lvl++) {
  const uint64_t slot = tbl + ((addr >> (39u - lvl * 9u)) & 511u) * 8u; uint64_t ent = 0;
  if (!fwm_ram_range(slot, 8) || !fwm_owned_page(m.memory, m.memory->ram[fwm_ram_index(slot)]) || !fwm_read_ram(m.memory, slot, &ent, 8)) {
   lt(io, "PCI_PT.PTE_UNREADABLE path="); lt(io, path); lt(io, " slot="); lh(io, slot); lt(io, "\n"); break;
  }
  lt(io, "PCI_PT.PTE path="); lt(io, path); lt(io, " address="); lh(io, addr); lt(io, " level="); lh(io, lvl);
  lt(io, " slot="); lh(io, slot); lt(io, " entry="); lh(io, ent); lt(io, "\n");
  if (!(ent & 1u) || (ent & 128u) || lvl == 3u) break;
  tbl = ent & io.walk_phys_page_mask;
 }
}
bool insn_failed(syle_pci_pt_failure &f, const char *reason, unsigned cpu, const fmm_memory &m, const fat_exit &e,
                 const uint64_t regs[16], const uint8_t *b, size_t n, const guest_mmio_mov *mov, const syle_pci_pt_access_io &io) noexcept {
 pci_pt_mmio_failed(f, 2u, m, e, io); f.reason = reason; f.count = n < 15u ? n : 15u;
 for (size_t i = 0; i < f.count; i++) f.bytes[i] = b[i];
 lt(io, "PCI_PT.INSTRUCTION_FAILED reason="); lt(io, reason); lt(io, " cpu="); lh(io, cpu);
 lt(io, " fetched="); lh(io, n); lt(io, " fetch_short="); lh(io, n < 15u ? 1u : 0u); lt(io, "\n");
 for (size_t i = 0; i < n; i++) { lt(io, "PCI_PT.INSN_BYTE offset="); lh(io, i); lt(io, " value="); lh(io, b[i]); lt(io, "\n"); }
 static constexpr const char *const kNames[16] = {"rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi","r8","r9","r10","r11","r12","r13","r14","r15"};
 for (unsigned i = 0; i < 16u; i++) { lt(io, "PCI_PT.REG name="); lt(io, kNames[i]); lt(io, " value="); lh(io, regs[i]); lt(io, "\n"); }
 lt(io, "PCI_PT.INSTRUCTION_STATE cr0="); lh(io, m.cr0); lt(io, " cr4="); lh(io, m.cr4); lt(io, " efer="); lh(io, m.efer);
 lt(io, " cs_base="); lh(io, m.cs_base); lt(io, " cs_selector="); lh(io, m.cs_selector); lt(io, " rflags="); lh(io, e.rflags); lt(io, "\n");
 if (mov) { lt(io, "PCI_PT.DECODED width="); lh(io, mov->width); lt(io, " write="); lh(io, mov->write ? 1u : 0u); lt(io, " linear="); lh(io, mov->linear); lt(io, " next_rip="); lh(io, mov->next_rip); lt(io, "\n"); }
 log_walk(m, e.rip, "instruction", io);
 if (n < 15u && (e.rip & 4095u) > 4096u - 15u && e.rip <= UINT64_MAX - 14u)
  log_walk(m, (e.rip + 14u) & ~UINT64_C(4095), "instruction_next_page", io);
 return false;
}
bool string_mmio(syle_pci_pt_failure &f, const fmm_memory &m, const fat_exit &e, uint64_t g[15], const guest_mmio_string &s, const syle_pci_pt_access_io &io) noexcept {
 const bool wr = (e.qualification & 2u) != 0;
 const uint64_t dev = wr ? s.dest : s.source, ram = wr ? s.source : s.dest, pg = e.physical & ~UINT64_C(4095);
 if (!(m.cs_ar & (1u << 13)) || (e.physical & (s.width - 1u)) || !validate_mmio(io, m, dev, s.width, wr, e, pg)) return pci_pt_mmio_failed(f, 3u, m, e, io);
 uint8_t *bytes = nullptr;
 if (!fmm_prepare_ram_operand(&m, ram, s.width, !wr, &bytes)) return pci_pt_mmio_failed(f, 5u, m, e, io);
 uint64_t val = 0;
 if (wr) for (unsigned i = 0; i < s.width; i++) val |= static_cast<uint64_t>(bytes[i]) << (i * 8u);
 if (!io.device_access || !io.device_access(io.ctx, e.physical, s.width, false, wr, &val)) return pci_pt_mmio_failed(f, 4u, m, e, io);
 if (!wr) for (unsigned i = 0; i < s.width; i++) bytes[i] = static_cast<uint8_t>(val >> (i * 8u));
 g[4] = s.next_source; g[5] = s.next_dest; g[2] = s.count;
 return (!(e.rflags & 0x10000u) || io.vmwrite(io.ctx, 0x6820, e.rflags & ~UINT64_C(0x10000))) && io.vmwrite(io.ctx, 0x681e, s.next_rip);
}
}
void pci_pt_failure_tail(const syle_pci_pt_failure &f, const syle_pci_pt_access_io &io) noexcept {
 if (!f.stage) return;
 lt(io, "PCI_PT.FAILURE_TAIL stage="); lh(io, f.stage); lt(io, " cpu="); lh(io, f.cpu); lt(io, " rip="); lh(io, f.rip); lt(io, " gpa="); lh(io, f.gpa);
 if (f.reason) { lt(io, " reason="); lt(io, f.reason); lt(io, "\n"); }
 lt(io, " fetched="); lh(io, f.count);
 for (size_t i = 0; i < f.count; i++) { lt(io, " byte="); lh(io, f.bytes[i]); }
}
bool pci_pt_mmio_failed(syle_pci_pt_failure &f, unsigned stage, const fmm_memory &m, const fat_exit &e, const syle_pci_pt_access_io &io) noexcept {
 if (stage) { f.stage = stage; f.rip = e.rip; f.gpa = e.physical; }
 syle_diag_direct();
 lt(io, "PCI_PT.MMIO_FAILED stage="); lh(io, stage); lt(io, " rip="); lh(io, e.rip); lt(io, " gla="); lh(io, e.linear);
 lt(io, " gpa="); lh(io, e.physical); lt(io, " qual="); lh(io, e.qualification); lt(io, " cr3="); lh(io, m.cr3);
 lt(io, " cs_ar="); lh(io, m.cs_ar); lt(io, " dr7="); lh(io, e.dr7); lt(io, " event="); lh(io, e.entry_event);
 lt(io, " blocking="); lh(io, e.blocking); lt(io, " debug="); lh(io, e.pending_debug); lt(io, " ds="); lh(io, e.ds_base);
 lt(io, " es="); lh(io, e.es_base); lt(io, " ss="); lh(io, e.ss_base); lt(io, "\n");
 log_walk(m, e.linear, "data", io); return false;
}
bool pci_pt_cpu_mmio(syle_pci_pt_failure &f, const fmm_memory &m, const fat_exit &e, uint64_t g[15], unsigned cpu, const syle_pci_pt_access_io &io) noexcept {
 if (!io.device_access || !io.vmwrite) return false;
 f = {}; f.cpu = cpu;
 static constexpr unsigned kIdx[16] = {0,2,3,1,15,6,4,5,7,8,9,10,11,12,13,14};
 if (e.ds_base || e.es_base || e.ss_base || e.entry_event || e.vectoring || (e.blocking & ~UINT64_C(8)) || e.pending_debug || e.dr7 != 0x400u)
  return pci_pt_mmio_failed(f, 1u, m, e, io);
 uint64_t regs[16]{}; for (unsigned i = 0; i < 16u; i++) regs[i] = i == 4u ? e.rsp : g[kIdx[i]];
 uint8_t bytes[15]{}; const size_t n = fmm_fetch(&m, e.rip, bytes);
 if (io.allow_string_mmio) { guest_mmio_string s{}; if (guest_mmio_string_decode(bytes, n, e.rip, regs, e.rflags, &s)) return string_mmio(f, m, e, g, s, io); }
 guest_mmio_mov mov{};
 if (!n) return insn_failed(f, "fetch", cpu, m, e, regs, bytes, n, nullptr, io);
 if (!guest_mmio_mov_decode(bytes, n, e.rip, regs, &mov)) return insn_failed(f, "decode", cpu, m, e, regs, bytes, n, nullptr, io);
 if (e.physical & (mov.width - 1u)) return insn_failed(f, "alignment", cpu, m, e, regs, bytes, n, &mov, io);
 const uint64_t pg = e.physical & ~UINT64_C(4095);
 if (!validate_mmio(io, m, mov.linear, mov.width, mov.write, e, pg)) return pci_pt_mmio_failed(f, 3u, m, e, io);
 uint64_t val = mov.store_value;
 if (!io.device_access(io.ctx, e.physical, mov.width, false, mov.write, &val)) return pci_pt_mmio_failed(f, 4u, m, e, io);
 if (!mov.write) {
  uint64_t upd = 0; if (!guest_mmio_mov_load_value(&mov, regs[mov.reg], val, &upd)) return false;
  if (mov.reg == 4u) { if (!io.vmwrite(io.ctx, 0x681c, upd)) return false; } else g[kIdx[mov.reg]] = upd;
 }
 return (!(e.rflags & 0x10000u) || io.vmwrite(io.ctx, 0x6820, e.rflags & ~UINT64_C(0x10000))) && io.vmwrite(io.ctx, 0x681e, mov.next_rip);
}
bool pci_pt_cpu_io(uint64_t g[15], uint64_t rip, uint64_t q, unsigned len, const syle_pci_pt_access_io &io) noexcept {
 if (!io.io_fetch || !io.device_access || !io.vmwrite) return false;
 uint8_t bytes[15]{}; const size_t n = io.io_fetch(io.ctx, rip, bytes);
 const unsigned port = static_cast<unsigned>((q >> 16) & 0xffffu), size = static_cast<unsigned>(q & 7u), w = size == 3u ? 4u : size == 1u ? 2u : 1u;
 if (!vmx_scalar_io_encoding(q, len, bytes, n) || (!(q & 64u) && static_cast<uint16_t>(g[3]) != port)) return false;
 uint64_t val = g[0];
 if (!io.device_access(io.ctx, port, w, true, !(q & 8u), &val) || !io.vmwrite(io.ctx, 0x681e, rip + len)) return false;
 if (q & 8u) { const uint64_t mask = w == 4u ? UINT32_MAX : (UINT64_C(1) << (w * 8u)) - 1u; g[0] = w == 4u ? val : (g[0] & ~mask) | (val & mask); }
 return true;
}
bool pci_pt_checked_access(uint64_t a, unsigned w, bool io, bool wr, uint64_t *v,
                           bool (*raw_access)(uint64_t, unsigned, bool, bool, uint64_t *)) noexcept {
 if (!v || !raw_access || (w != 1u && w != 2u && w != 4u && (io || w != 8u))) return false;
 if (io ? a > UINT64_C(0x10000) - w : a > UINT64_MAX - (w - 1u)) return false;
 uint64_t staged = *v;
 if (!raw_access(a, w, io, wr, &staged)) return false;
 *v = staged;
 return true;
}
void pci_pt_periodic_dump(syle_pci_pt_dump_state &s, uint64_t reference, bool do_checkpoint,
                          void (*log_status)(void), bool (*checkpoint)(void)) noexcept {
 if (reference < s.next_dump) return;
 if (s.next_dump) {
  if (log_status) log_status();
  if (do_checkpoint && checkpoint) checkpoint();
  if (s.dumps < 4u) s.dumps++;
 }
 s.next_dump = reference + (s.dumps < 4u ? UINT64_C(150000000) : UINT64_C(600000000));
}
}
extern "C" {
void syle_pci_pt_failure_tail(const struct syle_pci_pt_failure *f, const struct syle_pci_pt_access_io *io) { if (f && io) syle::pci_pt::pci_pt_failure_tail(*f, *io); }
bool syle_pci_pt_mmio_failed(struct syle_pci_pt_failure *f, unsigned s, const struct fmm_memory *m, const struct fat_exit *e, const struct syle_pci_pt_access_io *io) { return f && m && e && io && syle::pci_pt::pci_pt_mmio_failed(*f, s, *m, *e, *io); }
bool syle_pci_pt_cpu_mmio(struct syle_pci_pt_failure *f, const struct fmm_memory *m, const struct fat_exit *e, uint64_t g[15], unsigned cpu, const struct syle_pci_pt_access_io *io) { return f && m && e && g && io && syle::pci_pt::pci_pt_cpu_mmio(*f, *m, *e, g, cpu, *io); }
bool syle_pci_pt_cpu_io(uint64_t g[15], uint64_t rip, uint64_t q, unsigned len, const struct syle_pci_pt_access_io *io) { return g && io && syle::pci_pt::pci_pt_cpu_io(g, rip, q, len, *io); }
bool syle_pci_pt_checked_access(uint64_t a, unsigned w, bool io, bool wr, uint64_t *v, bool (*raw_access)(uint64_t, unsigned, bool, bool, uint64_t *)) { return syle::pci_pt::pci_pt_checked_access(a, w, io, wr, v, raw_access); }
void syle_pci_pt_periodic_dump(struct syle_pci_pt_dump_state *s, uint64_t reference, bool do_checkpoint, void (*log_status)(void), bool (*checkpoint)(void)) { if (s) syle::pci_pt::pci_pt_periodic_dump(*s, reference, do_checkpoint, log_status, checkpoint); }
}
