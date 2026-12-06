// Transaction endpoints are covered separately. This fixture permits the
// routing-only tests to replace just the endpoints they exercise.
#include "../../hvpp/vm/uefi_exits.h"
#include "../../hvpp/hv/pci_pt_access.h"
#include "../../hvpp/vm/firmware_observe.hpp"
#include "../../hvpp/vm/devices/state.h"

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
