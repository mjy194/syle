#include "../../include/krnl/boot.hpp"
#include "../../include/hv/hv.hpp"

extern "C" void krnl_boot_handoff(const krnl::boot::handoff_context *) noexcept {
    syle::hv::probe_platform();
}
