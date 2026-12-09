#include <stdbool.h>
#include <stdint.h>

/* Hv#1 reference counter and reference page MSRs, after feature admission.
 * Reuse the armed #GP/#UD fixup instead of issuing an unchecked MSR access. */
extern "C" {
extern volatile uint64_t lvn_armed_rip;
extern const uint8_t lvn_exception_hook_present __attribute__((weak));
bool lvn_read_raw(void *, uint32_t, uint64_t *);
bool lvn_write_raw(void *, uint32_t, uint64_t);
bool lvn_read_clock_reference(uint64_t *v);
bool lvn_read_reference_tsc_page_msr(uint64_t *v);
bool lvn_write_reference_tsc_page_msr(uint64_t value);
}

namespace {

bool clock_msr_allowed() noexcept {
    uint16_t cs = 0;
    uint64_t flags = 0;
    __asm__ volatile("mov %%cs,%0" : "=r"(cs));
    __asm__ volatile("pushfq;pop %0" : "=r"(flags));
    return !(cs & 3u) && !(flags & 512u) && !lvn_armed_rip && &lvn_exception_hook_present != nullptr &&
           lvn_exception_hook_present == 1;
}

}  // namespace

bool lvn_read_clock_reference(uint64_t *v) {
    return v && clock_msr_allowed() && lvn_read_raw(nullptr, 0x40000020u, v);
}

bool lvn_read_reference_tsc_page_msr(uint64_t *v) {
    return v && clock_msr_allowed() && lvn_read_raw(nullptr, 0x40000021u, v);
}

bool lvn_write_reference_tsc_page_msr(uint64_t value) {
    return clock_msr_allowed() && lvn_write_raw(nullptr, 0x40000021u, value);
}
