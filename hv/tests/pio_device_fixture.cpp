// Transaction endpoints are covered separately. This fixture permits the
// routing-only tests to replace just the endpoints they exercise.
#include "../../hvpp/vm/uefi_exits.h"
#include "../../hvpp/vm/devices/pci_pt_access.h"
#include "../../hvpp/vm/firmware_observe.hpp"
#include "../../hvpp/vm/devices/state.h"
#include "../../hvpp/vm/devices/legacy_adapters.h"
#include "../../hvpp/vm/devices/pio_adapters.h"
#include "../../hvpp/vm/devices/legacy_runtime.h"
#include "../../hvpp/vm/devices/ps2_runtime.h"

extern "C" [[gnu::weak]] bool syle_uefi_cmos(const syle_uefi_pio *, uint64_t *, const firmware_exit_frame *, bool) {
    __builtin_trap();
}
extern "C" [[gnu::weak]] bool syle_pci_pt_cpu_io(uint64_t *, uint64_t, uint64_t, unsigned, const syle_pci_pt_access_io *) {
    __builtin_trap();
}
bool syle::vm_runtime::console_cpu_config(fcon_state &, uint32_t, uint64_t *, uint64_t, uint64_t, unsigned,
                                          const syle_console_io &) noexcept {
    __builtin_trap();
}

extern "C" [[gnu::weak]] bool syle_uart_io(firmware_memory *, lpd_domain *, const struct syle_uart_io *,
                                          uint64_t *, uint64_t, uint64_t, unsigned) {
    __builtin_trap();
}
extern "C" [[gnu::weak]] bool lp80_io(lp80_state *, const uint64_t *, uint64_t, unsigned, uint64_t,
                                    uint64_t, unsigned, void *, bool (*)(void *, uint32_t, uint64_t)) {
    __builtin_trap();
}
extern "C" [[gnu::weak]] bool lpd_ports(lpd_domain *, uint64_t *, uint64_t, uint64_t, unsigned,
                                      uint64_t, void *, bool (*)(void *, uint32_t, uint64_t)) {
    __builtin_trap();
}
extern "C" [[gnu::weak]] bool syle_ps2_runtime_io(ps2_controller_state *, const ps2_controller_ops *, uint64_t,
                                                 bool, uint64_t *, uint64_t, uint64_t, unsigned,
                                                 bool (*)(unsigned, uint64_t)) {
    __builtin_trap();
}
extern "C" [[gnu::weak]] bool syle_legacy_pit2_io(lpit2 *, bool *, uint64_t, uint64_t, uint64_t *, uint64_t,
                                                 uint64_t, unsigned, bool (*)(void *, uint32_t, uint64_t)) {
    __builtin_trap();
}
