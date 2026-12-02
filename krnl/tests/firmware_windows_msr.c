#include "../../hv/firmware_windows_msr.h"
#include <assert.h>

static void put(struct win_cpu_msrs *cpu, unsigned reg, uint64_t value) {
 assert(win_model_msr(cpu, reg, true, &value) == WIN_MSR_VALID);
}
int main(void) {
 struct win_cpu_msrs cpu = {0}, other = {0};
 uint64_t value = 0;
 assert(win_model_msr(&cpu, 0xfe, false, &value) == WIN_MSR_VALID && value == 0x508);
 assert(win_model_msr(&cpu, 0xfe, true, &value) == WIN_MSR_INVALID);
 assert(win_model_msr(&cpu, 0x179, false, &value) == WIN_MSR_VALID && value == 4);
 put(&cpu, 0x404, UINT64_MAX);
 assert(win_model_msr(&other, 0x404, false, &value) == WIN_MSR_VALID && !value);
 assert(win_model_msr(&cpu, 0x404, false, &value) == WIN_MSR_VALID && value == UINT64_MAX);
 assert(win_model_msr(&cpu, 0x405, true, &value) == WIN_MSR_INVALID);
 assert(win_model_msr(&cpu, 0x410, false, &value) == WIN_MSR_UNKNOWN);
 assert(win_types(0x070605040100ULL, true) && !win_types(7, false) && !win_types(2, true));
 put(&cpu, 0x250, 0x0104);
 put(&cpu, 0x259, 5);
 put(&cpu, 0x26f, UINT64_C(6)<<56);
 put(&cpu, 0x200, 0x100006);
 put(&cpu, 0x201, 0xfff00800);
 put(&cpu, 0x202, 0x180004);
 put(&cpu, 0x203, 0xfff80800);
 assert(win_mtrr_type(&cpu, 0x100000) == 0);
 put(&cpu, 0x2ff, 0xc01);
 assert(win_mtrr_type(&cpu, 0) == 4 && win_mtrr_type(&cpu, 65536) == 1);
 assert(win_mtrr_type(&cpu, 0xa0000) == 5 && win_mtrr_type(&cpu, 0xfffff) == 6);
 assert(win_mtrr_type(&cpu, 0x100000) == 6 && win_mtrr_type(&cpu, 0x180000) == 4);
 assert(win_mtrr_type(&cpu, 0x200000) == 1);
 put(&cpu, 0x202, 0x180000);
 assert(win_mtrr_type(&cpu, 0x180000) == 0);
 assert(win_model_msr(&cpu, 0x1a0, false, &value) == WIN_MSR_VALID && value == 0x1801);
 put(&cpu, 0x1a0, value);
 value = 0;
 assert(win_model_msr(&cpu, 0x1a0, true, &value) == WIN_MSR_INVALID);
#ifdef SYLE_WINDOWS_RAM_4G
 put(&other, 0x200, UINT64_C(0x100000006));
 put(&other, 0x201, UINT64_C(0xffff00800));
 put(&other, 0x2ff, 0x800);
 assert(win_mtrr_type(&other, UINT64_C(0x100001000)) == 6);
 assert(win_mtrr_type(&other, 0x1000) == 0);
#endif
 value = UINT64_C(1)<<WIN_PHYS_BITS;
 assert(win_model_msr(&cpu, 0x200, true, &value) == WIN_MSR_INVALID && cpu.ranges[0] == 0x100006);
 value = 0x807;
 assert(win_model_msr(&cpu, 0x2ff, true, &value) == WIN_MSR_INVALID && cpu.default_type == 0xc01);
}
