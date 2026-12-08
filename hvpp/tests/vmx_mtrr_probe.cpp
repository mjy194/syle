#include "../hv/vmx/mtrr_memory.hpp"
#include "../hv/vmx/vmx_probe.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>

namespace {

    constexpr uint64_t kPage = 4096u;

    syle::vmx::mtrr_snapshot baseline() noexcept {
        syle::vmx::mtrr_snapshot s{};
        s.physical_bits = 48u;
        s.cpu_mtrr = 1u;
        s.cpu_pat = 1u;
        s.def_type = 0x806u;
        s.pat = 6u;
        return s;
    }

    void set_range(syle::vmx::mtrr_snapshot &s, unsigned n, uint64_t base, uint64_t size, unsigned type) noexcept {
        s.variable[n].base = base | type;
        s.variable[n].mask = (((uint64_t{1} << s.physical_bits) - 1u) & ~(size - 1u)) | 0x800u;
        s.cap = (s.cap & ~uint64_t{255}) | (n + 1u);
    }

    void test_mtrr_policy() {
        auto s = baseline();
        assert(s.is_wb_page(0x4000000u));
        assert(s.is_wb_page(uint64_t{0x100000000}));
        assert(s.is_wb_page((uint64_t{1} << 48) - kPage));
        assert(!s.is_wb_page(uint64_t{1} << 48));
        assert(!s.is_wb_page(1u));

        auto check_bad = [](auto mutate) {
            auto bad = baseline();
            mutate(bad);
            assert(!bad.is_wb_page(0x4000000u));
        };
        check_bad([](auto &x) { x.cpu_mtrr = 0u; });
        check_bad([](auto &x) { x.cpu_pat = 0u; });
        check_bad([](auto &x) { x.physical_bits = 31u; });
        check_bad([](auto &x) { x.physical_bits = 53u; });
        check_bad([](auto &x) { x.cr0 = uint64_t{1} << 29; });
        check_bad([](auto &x) { x.cr0 = uint64_t{1} << 30; });
        check_bad([](auto &x) { x.pat = 0u; });
        check_bad([](auto &x) { x.pat = 4u; });
        check_bad([](auto &x) { x.def_type = 6u; });
        check_bad([](auto &x) { x.def_type = 0x802u; });
        check_bad([](auto &x) { x.def_type = 0x100806u; });
        check_bad([](auto &x) { x.def_type = 0xc06u; });  // fixed enabled without cap

        s = baseline();
        s.def_type = 0x800u;
        set_range(s, 0u, 0x4000000u, 0x200000u, 6u);
        assert(!s.is_wb_page(0x4000000u - kPage));
        assert(s.is_wb_page(0x4000000u));
        assert(s.is_wb_page(0x4200000u - kPage));
        assert(!s.is_wb_page(0x4200000u));

        set_range(s, 1u, 0x4000000u, kPage, 6u);
        assert(s.is_wb_page(0x4000000u));
        s.variable[1].base = 0x4000004u;  // WB / WT is WT
        assert(!s.is_wb_page(0x4000000u));
        s.variable[1].base = 0x4000000u;  // UC dominates
        assert(!s.is_wb_page(0x4000000u));
        s.variable[1].base = 0x4000001u;  // undefined mix
        assert(!s.is_wb_page(0x4000000u));
        s.variable[1].mask = 0u;  // disabled range ignored
        assert(s.is_wb_page(0x4000000u));
        s.variable[0].mask |= 0x1000u;  // noncontiguous
        assert(!s.is_wb_page(0x4000000u));

        s = baseline();
        set_range(s, 0u, 0x4001000u, 0x200000u, 6u);  // base misalignment
        assert(!s.is_wb_page(0x4000000u));

        s = baseline();
        set_range(s, 0u, 0x4000000u, 0x200000u, 6u);
        s.variable[0].base |= uint64_t{1} << 48;
        assert(!s.is_wb_page(0x4000000u));

        s = baseline();
        set_range(s, 0u, 0x4000000u, 0x200000u, 6u);
        s.variable[0].mask |= 0x100u;
        assert(!s.is_wb_page(0x4000000u));

        // All 88 fixed-MTRR intervals and their first/last pages.
        s = baseline();
        s.cap = 0x100u;
        s.def_type = 0xc00u;
        for (unsigned reg = 0; reg < 11u; ++reg) {
            for (unsigned byte = 0; byte < 8u; ++byte) {
                uint64_t base = 0u;
                uint64_t step = 0u;
                if (reg == 0u) {
                    base = 0u;
                    step = 0x10000u;
                } else if (reg < 3u) {
                    base = 0x80000u + (reg - 1u) * 0x20000u;
                    step = 0x4000u;
                } else {
                    base = 0xc0000u + (reg - 3u) * 0x8000u;
                    step = 0x1000u;
                }
                s.fixed[reg] = uint64_t{6} << (byte * 8u);
                assert(s.is_wb_page(base + byte * step));
                assert(s.is_wb_page(base + (byte + 1u) * step - kPage));
                s.fixed[reg] = 0u;
                assert(!s.is_wb_page(base + byte * step));
            }
        }

        // Fixed ranges override a matching UC variable range.
        s.fixed[0] = 6u;
        set_range(s, 0u, 0u, 0x100000u, 0u);
        assert(s.is_wb_page(0u));
        assert(!s.is_wb_page(0x100000u));
    }

    void test_vmx_caps_gate() {
        syle::vmx::caps good{};
        good.feature_control = 5u;
        good.basic = (uint64_t{6} << 50) | (uint64_t{4096} << 32) | 42u;
        good.cr0_fixed0 = 0x80000001u;
        good.cr0_fixed1 = ~uint64_t{0};
        good.cr4_fixed0 = uint64_t{1} << 13;
        good.cr4_fixed1 = ~uint64_t{0};
        good.cr0 = 0x80000001u;
        assert(syle::vmx::check_caps(good) == nullptr);

        auto check_reason = [&](auto mutate, const char *expected) {
            auto c = good;
            mutate(c);
            const char *got = syle::vmx::check_caps(c);
            assert(got != nullptr && std::strcmp(got, expected) == 0);
        };

        check_reason([](auto &c) { c.feature_control = 0u; }, "FEATURE_CONTROL_UNLOCKED");
        check_reason([](auto &c) { c.feature_control = 1u; }, "FIRMWARE_DISABLED");
        check_reason([&](auto &c) { c.basic = good.basic | (uint64_t{1} << 31); }, "INVALID_BASIC");
        check_reason([](auto &c) { c.basic = uint64_t{6} << 50; }, "INVALID_BASIC");
        check_reason([](auto &c) { c.basic = (uint64_t{6} << 50) | (uint64_t{4097} << 32); }, "INVALID_BASIC");
        check_reason([](auto &c) { c.basic = uint64_t{4096} << 32; }, "UNSUPPORTED_MEMORY_TYPE");
        check_reason([](auto &c) { c.cr4 = uint64_t{1} << 13; }, "ALREADY_VMXE");
        check_reason([](auto &c) { c.cr0 = 1u; }, "CR0_FIXED_BITS");
        check_reason([](auto &c) { c.cr0_fixed1 = 1u; }, "CR0_FIXED_BITS");
        check_reason([](auto &c) { c.cr4_fixed1 = 0u; }, "CR4_FIXED_BITS");
        check_reason([](auto &c) { c.cr4_fixed0 = (uint64_t{1} << 13) | (uint64_t{1} << 20); }, "CR4_FIXED_BITS");

        auto low_4g = good;
        low_4g.basic |= uint64_t{1} << 48;
        assert(syle::vmx::check_caps(low_4g) == nullptr);
    }

}  // namespace

int main() {
    test_mtrr_policy();
    test_vmx_caps_gate();
    std::puts("VMX MTRR & capability gate (C++20): PASS");
    return 0;
}
