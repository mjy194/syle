#include "../../hvpp/hv/vmx/mtrr_memory.hpp"

static syle::vmx::mtrr_snapshot snapshot{};

extern "C" void test_mtrr_type(uint64_t type) {
    snapshot.physical_bits = 36;
    snapshot.cpu_pat = snapshot.cpu_mtrr = true;
    snapshot.pat = 6;
    snapshot.def_type = type;
}

extern "C" int vmx_memory_region_wb(uint64_t physical) {
    return snapshot.is_wb_page(physical);
}
