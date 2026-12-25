#include "smp_vmx.h"
#include "../../include/krnl/page.hpp"
#include "../../hvpp/hv/vmx/mtrr_memory.hpp"

bool smp_vmx_page_wb(uint64_t hpa) {
    return krnl::page::ref().is_wb(krnl::mem::hpa{hpa}) &&
           syle::vmx::mtrr_snapshot::is_current_wb_page(hpa);
}
