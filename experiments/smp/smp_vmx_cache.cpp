#include "smp_vmx.h"
#include "../../include/krnl/mem.hpp"
#include "../../hvpp/hv/vmx/mtrr_memory.hpp"
#ifdef SYLE_KERNEL
#include "../../include/syle/host_memory.h"
#endif

bool smp_vmx_page_wb(uint64_t hpa) {
    return krnl::mem::pgt::is_wb(krnl::mem::hpa{hpa}) &&
           syle::vmx::mtrr_snapshot::is_current_wb_page(hpa);
}

#ifdef SYLE_KERNEL
extern "C" {
uint64_t pmm_alloc_page_below(uint64_t limit) {
    return krnl::mem::alloc_below(limit).pa.val;
}
int pmm_free_page(uint64_t address) {
    return krnl::mem::free(krnl::mem::hpa{address}) ? 1 : 0;
}
uint64_t paging_root(void) {
    return krnl::mem::pgt::root();
}
void *paging_phys_to_virt(uint64_t physical) {
    return krnl::mem::view(krnl::mem::hpa{physical}).get();
}
int paging_smp_prepare(uint64_t trampoline, uint64_t lapic) {
    return krnl::mem::pgt::prepare_smp(trampoline, lapic) ? 1 : 0;
}
void paging_note_ap_start(void) {
    krnl::mem::pgt::note_ap_start();
}
}
#endif
