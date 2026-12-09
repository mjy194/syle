#ifndef SYLE_VM_VCPU_CPU_MODEL_HPP
#define SYLE_VM_VCPU_CPU_MODEL_HPP

#include <stddef.h>
#include <stdint.h>

namespace syle {

    struct host_caps {
            uint32_t max_basic{};
            uint32_t max_ext{};
            uint32_t basic_edx{};
            uint32_t ext_edx{};
            uint8_t phys_bits{};
            uint8_t virt_bits{};
    };

    struct cpuid_leaf {
            uint32_t eax{};
            uint32_t ebx{};
            uint32_t ecx{};
            uint32_t edx{};
    };

    struct cr_state {
            uint64_t cr0{};
            uint64_t cr3{};
            uint64_t cr4{};
            uint64_t efer{};
            bool ia32e{};
    };

    enum class cr_reg : uint8_t {
        cr0 = 0,
        cr3 = 1,
        cr4 = 2,
        efer = 3,
    };

    namespace detail {
        constexpr uint32_t cpu_bit32(unsigned n) noexcept {
            return UINT32_C(1) << n;
        }
    }  // namespace detail

    struct cpu_model_cfg {
            static constexpr uint32_t bit32(unsigned n) noexcept { return detail::cpu_bit32(n); }

            static constexpr uint32_t kFwBaseEdx =
                detail::cpu_bit32(0) | detail::cpu_bit32(5) | detail::cpu_bit32(6) | detail::cpu_bit32(7) | detail::cpu_bit32(8) | detail::cpu_bit32(15) | detail::cpu_bit32(23) | detail::cpu_bit32(24) |
                detail::cpu_bit32(25) | detail::cpu_bit32(26);
            static constexpr uint32_t kFwBaseExtEdx = detail::cpu_bit32(29);
            static constexpr uint32_t kCapDe = detail::cpu_bit32(2);
            static constexpr uint32_t kCapPse = detail::cpu_bit32(3);
            static constexpr uint32_t kCapTsc = detail::cpu_bit32(4);
            static constexpr uint32_t kCapApic = detail::cpu_bit32(9);
            static constexpr uint32_t kCapPge = detail::cpu_bit32(13);
            static constexpr uint32_t kLinuxBaseEdx =
                detail::cpu_bit32(0) | detail::cpu_bit32(3) | detail::cpu_bit32(4) | detail::cpu_bit32(5) | detail::cpu_bit32(6) | detail::cpu_bit32(8) | detail::cpu_bit32(13) | detail::cpu_bit32(15) |
                detail::cpu_bit32(24) | detail::cpu_bit32(25) | detail::cpu_bit32(26);
            static constexpr uint32_t kLinuxExtEdx = detail::cpu_bit32(11) | detail::cpu_bit32(20) | detail::cpu_bit32(29);

            uint32_t req_basic_edx{kFwBaseEdx};
            uint32_t req_ext_edx{kFwBaseExtEdx};
            uint64_t cr0_required{UINT64_C(0x10)};
            uint64_t cr0_allowed{UINT64_C(0xe005003f)};
            uint64_t cr4_required{0};
            uint64_t cr4_allowed{UINT64_C(0x660)};
            uint64_t efer_allowed{UINT64_C(0x500)};
            bool clamp_unknown_leaf{true};
            bool require_max_leaves{true};
            bool allow_high_ram{false};

            static constexpr cpu_model_cfg firmware_base() noexcept { return cpu_model_cfg{}; }

            static constexpr cpu_model_cfg firmware_mode(uint64_t cr4_mask = UINT64_C(0x660),
                                                         bool high_ram = false) noexcept {
                cpu_model_cfg c{};
                c.cr4_allowed = cr4_mask;
                c.efer_allowed = UINT64_C(0xd01);
                c.allow_high_ram = high_ram;
                return c;
            }

            static constexpr cpu_model_cfg firmware_apic() noexcept {
                cpu_model_cfg c{};
                c.req_basic_edx |= kCapApic;
                return c;
            }

            static constexpr cpu_model_cfg firmware_apic_de() noexcept {
                cpu_model_cfg c = firmware_apic();
                c.req_basic_edx |= kCapDe;
                return c;
            }

            static constexpr cpu_model_cfg firmware_apic_de_tsc() noexcept {
                cpu_model_cfg c = firmware_apic_de();
                c.req_basic_edx |= kCapTsc;
                return c;
            }

            static constexpr cpu_model_cfg conservative_linux() noexcept {
                cpu_model_cfg c{};
                c.req_basic_edx = kLinuxBaseEdx;
                c.req_ext_edx = kLinuxExtEdx;
                c.cr0_required = UINT64_C(0x80000031);
                c.cr0_allowed = UINT64_C(0x8005003b);
                c.cr4_required = UINT64_C(0x20);
                c.cr4_allowed = UINT64_C(0x6b0);
                c.efer_allowed = UINT64_C(0xd01);
                c.clamp_unknown_leaf = false;
                c.require_max_leaves = false;
                return c;
            }
    };

    class cpu_model final {
        public:
            static constexpr uint64_t kCr0Pe = UINT64_C(1);
            static constexpr uint64_t kCr0Et = UINT64_C(0x10);
            static constexpr uint64_t kCr0Nw = UINT64_C(1) << 29;
            static constexpr uint64_t kCr0Cd = UINT64_C(1) << 30;
            static constexpr uint64_t kCr0Pg = UINT64_C(1) << 31;
            static constexpr uint64_t kCr4Pae = UINT64_C(1) << 5;
            static constexpr uint64_t kEferLme = UINT64_C(0x100);
            static constexpr uint64_t kEferLma = UINT64_C(0x400);

            using ram_check_fn = bool (*)(uint64_t addr, uint64_t size) noexcept;

            constexpr cpu_model() noexcept = default;
            constexpr explicit cpu_model(const cpu_model_cfg &cfg) noexcept : _cfg(cfg) {}

            inline void configure(const cpu_model_cfg &cfg) noexcept { _cfg = cfg; }
            [[nodiscard]] constexpr const cpu_model_cfg &config() const noexcept { return _cfg; }

            [[nodiscard]] constexpr bool supported(const host_caps &h) const noexcept {
                if (h.phys_bits < 32u || h.phys_bits > 52u)
                    return false;
                if (_cfg.require_max_leaves) {
                    if (h.max_basic < 1u || h.max_ext < 0x80000008u || h.virt_bits < 48u || h.virt_bits > 57u)
                        return false;
                }
                return (h.basic_edx & _cfg.req_basic_edx) == _cfg.req_basic_edx &&
                       (h.ext_edx & _cfg.req_ext_edx) == _cfg.req_ext_edx;
            }

            [[nodiscard]] constexpr bool cpuid(const host_caps &h, uint32_t leaf, uint32_t sub,
                                               cpuid_leaf &out) const noexcept {
                (void)sub;
                if (!supported(h))
                    return false;
                cpuid_leaf r{};
                if (_cfg.clamp_unknown_leaf && ((leaf > 1u && leaf < 0x80000000u) || leaf > 0x80000008u))
                    leaf = 1u;
                switch (leaf) {
                    case 0u:
                        r = {1u, 0x756e6547u, 0x6c65746eu, 0x49656e69u};
                        break;
                    case 1u:
                        r.eax = 0x600u;
                        r.ebx = 1u << 16;
                        r.edx = _cfg.req_basic_edx;
                        break;
                    case 0x80000000u:
                        r.eax = 0x80000008u;
                        break;
                    case 0x80000001u:
                        r.edx = _cfg.req_ext_edx;
                        break;
                    case 0x80000008u:
                        r.eax = 32u | (48u << 8);
                        break;
                    default:
                        break;
                }
                out = r;
                return true;
            }

            [[nodiscard]] constexpr bool efer_ok(uint64_t v) const noexcept {
                return (v & ~_cfg.efer_allowed) == 0;
            }

            [[nodiscard]] constexpr bool cr0_ok(uint64_t v) const noexcept {
                return (v & _cfg.cr0_required) == _cfg.cr0_required && (v & ~_cfg.cr0_allowed) == 0;
            }

            [[nodiscard]] constexpr bool cr4_ok(uint64_t v) const noexcept {
                return (v & _cfg.cr4_required) == _cfg.cr4_required && (v & ~_cfg.cr4_allowed) == 0;
            }

            [[nodiscard]] bool cr_valid(const cr_state &s, uint64_t ram_limit,
                                        ram_check_fn ram_ok = nullptr) const noexcept;

            [[nodiscard]] bool write_cr(const cr_state &cur, uint64_t ram_limit, cr_reg reg, uint64_t val,
                                        cr_state &out, ram_check_fn ram_ok = nullptr) const noexcept;

        private:
            cpu_model_cfg _cfg{};
    };

}  // namespace syle

#endif /* SYLE_VM_VCPU_CPU_MODEL_HPP */
