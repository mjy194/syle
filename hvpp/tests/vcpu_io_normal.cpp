#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include <hv/vp.hpp>
#include "../vm/bus.hpp"
#include "../vm/irq/virq.hpp"
#include "../vm/vcpu/vcpu.hpp"

namespace {

    class normal_mock_hvcpu final : public syle::vp {
        public:
            syle::hv_gprs regs{};
            syle::hv_sregs sregs{};
            syle::hv_exit next_exit{};
            unsigned set_regs_calls{};
            unsigned run_calls{};
            uint64_t vtpr{};
            uint8_t last_tpr_threshold{};
            bool has_last_event{};
            syle::hv_event last_event{};
            unsigned event_calls{};
            bool event_busy{};
            bool last_irq_window{};
            unsigned irq_window_calls{};

            syle::hv_status bind_pcpu(uint32_t) noexcept override { return syle::hv_status::ok; }
            syle::hv_status pin_pcpu(bool) noexcept override { return syle::hv_status::ok; }
            bool pcpu_pinned() const noexcept override { return true; }
            syle::hv_status run(syle::hv_exit &out_exit) noexcept override {
                ++run_calls;
                out_exit = next_exit;
                return syle::hv_status::ok;
            }
            syle::hv_status get_regs(syle::hv_gprs &out) const noexcept override {
                out = regs;
                return syle::hv_status::ok;
            }
            syle::hv_status set_regs(const syle::hv_gprs &in) noexcept override {
                ++set_regs_calls;
                regs = in;
                return syle::hv_status::ok;
            }
            syle::hv_status get_sregs(syle::hv_sregs &out) const noexcept override {
                out = sregs;
                return syle::hv_status::ok;
            }
            syle::hv_status set_sregs(const syle::hv_sregs &in) noexcept override {
                sregs = in;
                return syle::hv_status::ok;
            }
            syle::hv_status get_msr(uint32_t msr, uint64_t &out) const noexcept override {
                out = (msr == 0x808u) ? vtpr : 0u;
                return syle::hv_status::ok;
            }
            syle::hv_status set_msr(uint32_t msr, uint64_t val) noexcept override {
                if (msr == 0x808u)
                    vtpr = val & 0xffu;
                return syle::hv_status::ok;
            }
            syle::hv_status set_controls(const syle::hv_cpu_controls &) noexcept override { return syle::hv_status::ok; }
            syle::hv_status inject_event(const syle::hv_event &ev) noexcept override {
                last_event = ev;
                has_last_event = true;
                ++event_calls;
                return event_busy ? syle::hv_status::busy : syle::hv_status::ok;
            }
            syle::hv_status request_irq_window(bool enable) noexcept override {
                last_irq_window = enable;
                ++irq_window_calls;
                return syle::hv_status::ok;
            }
            syle::hv_status set_tpr_threshold(uint8_t threshold) noexcept override {
                last_tpr_threshold = threshold;
                return syle::hv_status::ok;
            }
    };

    struct mock_io_dev {
            uint64_t last_pio_val{0x5au};
            uint64_t last_mmio_val{0x11223344u};
            unsigned pio_calls{};
            unsigned mmio_calls{};
            const unsigned *prepare_calls{};
            unsigned prepares_at_mmio{};
            bool reject_pio{};
            bool reject_mmio{};
    };

    syle::io_status io_dev_pio_tx(void *ctx, uint16_t, uint8_t, bool wr, uint64_t &val) noexcept {
        auto &d = *static_cast<mock_io_dev *>(ctx);
        ++d.pio_calls;
        if (d.reject_pio)
            return syle::io_status::rejected;
        if (wr)
            d.last_pio_val = val;
        else
            val = d.last_pio_val;
        return syle::io_status::ok;
    }

    syle::io_status io_dev_mmio_tx(void *ctx, uint64_t, uint8_t, bool wr, uint64_t &val) noexcept {
        auto &d = *static_cast<mock_io_dev *>(ctx);
        ++d.mmio_calls;
        if (d.prepare_calls)
            d.prepares_at_mmio = *d.prepare_calls;
        if (d.reject_mmio)
            return syle::io_status::rejected;
        if (wr)
            d.last_mmio_val = val;
        else
            val = d.last_mmio_val;
        return syle::io_status::ok;
    }

    constexpr syle::dev_ops make_io_dev_ops() noexcept {
        syle::dev_ops ops{};
        ops.pio_tx = io_dev_pio_tx;
        ops.mmio_tx = io_dev_mmio_tx;
        return ops;
    }
    constexpr syle::dev_ops kIoDevOps = make_io_dev_ops();

    struct mock_guest_mem {
            uint8_t code[16]{};
            size_t code_len{};
            static constexpr uint64_t code_base{0x1000u};
            uint8_t data[16]{};
            uint8_t data2[16]{};
            static constexpr uint64_t data_base{0x2000u};
            unsigned prepare_calls{};
            bool split_span{};
    };

    bool read_gva_cb(void *ctx, uint64_t gva, void *out, size_t len, const syle::hv_sregs &) noexcept {
        const auto &m = *static_cast<const mock_guest_mem *>(ctx);
        if (gva >= m.code_base && (gva - m.code_base) <= m.code_len &&
            len <= m.code_len - static_cast<size_t>(gva - m.code_base)) {
            std::memcpy(out, m.code + (gva - m.code_base), len);
            return true;
        }
        if (gva >= m.data_base && (gva - m.data_base) <= sizeof(m.data) &&
            len <= sizeof(m.data) - static_cast<size_t>(gva - m.data_base)) {
            std::memcpy(out, m.data + (gva - m.data_base), len);
            return true;
        }
        return false;
    }

    bool prepare_write_gva_cb(void *ctx, uint64_t gva, size_t len, const syle::hv_sregs &,
                              syle::vcpu::write_span &out) noexcept {
        auto &m = *static_cast<mock_guest_mem *>(ctx);
        if (gva < m.data_base)
            return false;
        const uint64_t offset = gva - m.data_base;
        if (offset > sizeof(m.data) || len == 0u || len > sizeof(m.data) - offset)
            return false;

        ++m.prepare_calls;
        out = {};
        out.ptr[0] = m.data + offset;
        out.len[0] = len;
        out.count = 1u;
        if (m.split_span && len > 1u) {
            const size_t first = len / 2u;
            out.len[0] = first;
            out.ptr[1] = m.data2;
            out.len[1] = len - first;
            out.count = 2u;
        }
        return true;
    }

    void setup_64bit_sregs(syle::hv_sregs &sr) noexcept {
        sr = {};
        sr.efer = UINT64_C(1) << 10;
        sr.cs.attr = UINT32_C(1) << 13;
    }

    void test_cpuid_lapic_reload() {
        normal_mock_hvcpu hw{};
        setup_64bit_sregs(hw.sregs);
        syle::bus bus{};
        syle::virq irq{};
        irq.admit_cpu(0u);
        auto *apic = irq.lapic(0u);
        assert(apic);
        apic->reset(0u, true);
        syle::vcpu vc{0u, hw};
        assert(vc.init(0u, syle::cpu_role::bsp) && vc.bind_vlapic(apic));
        syle::hv_exit ex{};
        for (unsigned count = 1; count <= 4; ++count) {
            vc.set_logical_count(count);
            hw.regs.rax = 1;
            hw.next_exit.reason = syle::exit_reason::cpuid;
            hw.next_exit.insn_len = 2;
            assert(vc.step_once(0u, 0u, bus, irq, ex) == syle::exit_act::cont);
            assert(((hw.regs.rbx >> 16) & 0xffu) == count);
        }
        auto cpuid15 = [&](uint32_t khz) {
            vc.set_tsc_khz(khz);
            hw.regs.rax = 0x15u;
            hw.regs.rcx = 0u;
            hw.next_exit.reason = syle::exit_reason::cpuid;
            hw.next_exit.insn_len = 2u;
            assert(vc.step_once(0u, 0u, bus, irq, ex) == syle::exit_act::cont);
        };
        cpuid15(3100000u);
        const auto crystal_khz = static_cast<uint32_t>(hw.regs.rcx) / 1000u;
        const auto numerator = static_cast<uint32_t>(hw.regs.rbx);
        const auto denominator = static_cast<uint32_t>(hw.regs.rax);
        assert(crystal_khz && numerator && denominator && numerator <= UINT32_MAX / crystal_khz);
        assert(crystal_khz * numerator / denominator == vc.tsc_khz());

        // Linux uses the same crystal for the periodic LAPIC. A 1 kHz crystal
        // yielded a zero initial count at HZ=250 and left a halted CPU asleep.
        const uint32_t reload = crystal_khz * 1000u / 250u / 16u;
        assert(reload == 250000u);
        // A 4297:1000 ratio would overflow a 32-bit crystal_kHz * numerator.
        cpuid15(4297000u);
        assert(!hw.regs.rax && !hw.regs.rbx && !hw.regs.rcx && !hw.regs.rdx);
        vc.set_tsc_khz(3100000u);

        mock_guest_mem mem{};
        mem.code[0] = 0x89u;
        mem.code[1] = 0x08u;  // MOV [rax], ecx
        mem.code_len = 2u;
        vc.bind_guest_mem_sink({&mem, read_gva_cb, nullptr, prepare_write_gva_cb});
        auto write_apic = [&](uint32_t offset, uint32_t value) {
            hw.regs.rip = mem.code_base;
            hw.regs.rax = UINT64_C(0xfee00000) + offset;
            hw.regs.rcx = value;
            hw.next_exit = {};
            hw.next_exit.reason = syle::exit_reason::mmio;
            hw.next_exit.guest_phys = hw.regs.rax;
            hw.next_exit.qual = 2u;
            assert(vc.step_once(0u, 0u, bus, irq, ex) == syle::exit_act::cont);
        };
        write_apic(syle::vlapic::reg_lvt_timer, (1u << 17) | 0xefu);
        write_apic(syle::vlapic::reg_timer_dcr, 3u);  // Divide by 16.
        write_apic(syle::vlapic::reg_timer_icr, reload);
        assert(vc.timer().periodic() && vc.timer().period_ns() == 4000000u);
        hw.regs.rflags = 0x202u;
        hw.next_exit = {};
        hw.next_exit.reason = syle::exit_reason::hlt;
        hw.next_exit.insn_len = 1u;
        assert(vc.step_once(0u, 0u, bus, irq, ex) == syle::exit_act::halt);
        for (unsigned tick = 1; tick <= 2; ++tick) {
            const uint64_t due = tick * 4000000u;
            assert(vc.timer().deadline_ns() == due);
            const auto runs = hw.run_calls;
            assert(vc.step_once(0u, due - 1u, bus, irq, ex) == syle::exit_act::halt);
            assert(hw.run_calls == runs && hw.event_calls == tick - 1u);
            assert(vc.step_once(0u, due, bus, irq, ex) == syle::exit_act::halt);
            assert(hw.run_calls == runs + 1u && hw.event_calls == tick);
            assert(hw.last_event.type == syle::event_type::ext_irq && hw.last_event.vector == 0xefu);
            apic->eoi();
        }
    }

    void test_custom_plat_conf_lapic_base() {
        normal_mock_hvcpu hw{};
        setup_64bit_sregs(hw.sregs);
        syle::bus bus{};
        syle::virq irq{};
        irq.admit_cpu(0u);
        auto *apic = irq.lapic(0u);
        assert(apic);
        apic->reset(0u, true);

        syle::vm_devices::plat_conf cfg{};
        cfg.lapic_base = UINT64_C(0xfef00000);
        assert(cfg.valid());

        syle::vcpu vc{0u, hw};
        assert(vc.init(0u, syle::cpu_role::bsp) && vc.bind_vlapic(apic));
        vc.set_platform_config(cfg);
        assert(vc.lapic_base() == cfg.lapic_base);

        mock_guest_mem mem{};
        mem.code[0] = 0x89u;
        mem.code[1] = 0x08u;  // MOV [rax], ecx
        mem.code_len = 2u;
        vc.bind_guest_mem_sink({&mem, read_gva_cb, nullptr, prepare_write_gva_cb});

        syle::hv_exit ex{};
        // Default 0xfee00000 must not route to vlapic when plat_conf overrides lapic_base.
        hw.regs.rip = mem.code_base;
        hw.regs.rax = UINT64_C(0xfee00000) + syle::vlapic::reg_tpr;
        hw.regs.rcx = 0x40u;
        hw.next_exit = {};
        hw.next_exit.reason = syle::exit_reason::mmio;
        hw.next_exit.guest_phys = hw.regs.rax;
        hw.next_exit.qual = 2u;
        assert(vc.step_once(0u, 0u, bus, irq, ex) == syle::exit_act::fault);
        assert(apic->tpr() == 0u);

        // Custom lapic_base routes directly to vlapic.
        hw.regs.rip = mem.code_base;
        hw.regs.rax = cfg.lapic_base + syle::vlapic::reg_tpr;
        hw.regs.rcx = 0x40u;
        hw.next_exit.guest_phys = hw.regs.rax;
        assert(vc.step_once(0u, 10u, bus, irq, ex) == syle::exit_act::cont);
        assert(apic->tpr() == 0x40u && hw.regs.rip == mem.code_base + 2u);
    }

}  // namespace

int main() {
    // 1. Scalar PIO: clean rejection preserves RIP/RAX; a valid IN commits.
    {
        normal_mock_hvcpu hw{};
        syle::bus b{};
        syle::virq irq{};
        mock_io_dev dev{};
        assert(b.register_pio(0x3f8u, 8u, &dev, &kIoDevOps));

        syle::vcpu vc{0u, hw};
        assert(vc.init(0u, syle::cpu_role::bsp));
        hw.regs.rip = 0x1000u;
        hw.regs.rax = 0x12345600u;
        hw.next_exit.reason = syle::exit_reason::io;
        hw.next_exit.insn_len = 1u;
        hw.next_exit.qual = (UINT64_C(0x3f8) << 16) | 8u;

        dev.reject_pio = true;
        syle::hv_exit ex{};
        assert(vc.step_once(0u, 100u, b, irq, ex) == syle::exit_act::fault);
        assert(!vc.faulted() && hw.regs.rip == 0x1000u && hw.regs.rax == 0x12345600u && dev.pio_calls == 1u);

        dev.reject_pio = false;
        assert(vc.step_once(0u, 300u, b, irq, ex) == syle::exit_act::cont);
        assert(!vc.faulted() && hw.regs.rip == 0x1001u && (hw.regs.rax & 0xffu) == 0x5au && dev.pio_calls == 2u);
        assert(b.try_close_all());
    }

    // 2. String PIO: clean device rejection rolls back; a valid split INS writes both segments.
    {
        normal_mock_hvcpu hw{};
        setup_64bit_sregs(hw.sregs);
        syle::bus b{};
        syle::virq irq{};
        mock_io_dev dev{};
        mock_guest_mem mem{};
        mem.data[0] = 0xabu;
        assert(b.register_pio(0x3f8u, 8u, &dev, &kIoDevOps));

        syle::vcpu vc{0u, hw};
        assert(vc.init(0u, syle::cpu_role::bsp));
        vc.bind_guest_mem_sink({&mem, read_gva_cb, nullptr, prepare_write_gva_cb});
        hw.regs.rip = 0x1000u;
        hw.regs.rsi = 0x2000u;
        hw.regs.rcx = 2u;
        hw.next_exit.reason = syle::exit_reason::io;
        hw.next_exit.insn_len = 2u;
        hw.next_exit.qual = (UINT64_C(0x3f8) << 16) | 16u | 32u;  // REP OUTSB

        dev.reject_pio = true;
        syle::hv_exit ex{};
        assert(vc.step_once(0u, 100u, b, irq, ex) == syle::exit_act::fault);
        assert(!vc.faulted() && hw.regs.rsi == 0x2000u && hw.regs.rcx == 2u && hw.regs.rip == 0x1000u);

        dev.reject_pio = false;
        assert(vc.step_once(0u, 200u, b, irq, ex) == syle::exit_act::cont);
        assert(!vc.faulted() && hw.regs.rsi == 0x2001u && hw.regs.rcx == 1u && (dev.last_pio_val & 0xffu) == 0xabu);

        // Prepare a valid two-segment INS destination. The device can decline without side effects.
        hw.regs.rip = 0x1000u;
        hw.regs.rdi = mem.data_base;
        hw.regs.rcx = 1u;
        hw.next_exit.insn_len = 1u;
        hw.next_exit.qual = (UINT64_C(0x3f8) << 16) | 3u | 8u | 16u;  // INSD
        dev.last_pio_val = 0x44332211u;
        mem.split_span = true;
        mem.data2[0] = 0xcdu;
        uint8_t ram_before[sizeof(mem.data)]{};
        uint8_t second_before[sizeof(mem.data2)]{};
        std::memcpy(ram_before, mem.data, sizeof(ram_before));
        std::memcpy(second_before, mem.data2, sizeof(second_before));
        const auto regs_before = hw.regs;
        const unsigned pio_before = dev.pio_calls;
        const unsigned prepare_before = mem.prepare_calls;
        const unsigned writes_before = hw.set_regs_calls;

        dev.reject_pio = true;
        assert(vc.step_once(0u, 300u, b, irq, ex) == syle::exit_act::fault);
        assert(!vc.faulted() && dev.pio_calls == pio_before + 1u &&
               mem.prepare_calls == prepare_before + 1u && hw.set_regs_calls == writes_before + 2u);
        assert(hw.regs.rip == regs_before.rip && hw.regs.rdi == regs_before.rdi &&
               hw.regs.rsi == regs_before.rsi && hw.regs.rcx == regs_before.rcx && hw.regs.rax == regs_before.rax);
        assert(std::memcmp(mem.data, ram_before, sizeof(ram_before)) == 0 &&
               std::memcmp(mem.data2, second_before, sizeof(second_before)) == 0);

        dev.reject_pio = false;
        assert(vc.step_once(0u, 400u, b, irq, ex) == syle::exit_act::cont);
        assert(!vc.faulted() && hw.regs.rip == regs_before.rip + 1u && hw.regs.rdi == regs_before.rdi + 4u &&
               dev.pio_calls == pio_before + 2u && mem.prepare_calls == prepare_before + 2u);
        assert(mem.data[0] == 0x11u && mem.data[1] == 0x22u && mem.data2[0] == 0x33u && mem.data2[1] == 0x44u);
        assert(b.try_close_all());
    }

    // 3. Scalar MMIO accept/reject and a valid MOVSB read into prepared RAM.
    {
        normal_mock_hvcpu hw{};
        setup_64bit_sregs(hw.sregs);
        syle::bus b{};
        syle::virq irq{};
        mock_io_dev dev{};
        mock_guest_mem mem{};
        mem.code[0] = 0x89u;
        mem.code[1] = 0x08u;  // MOV [rax], ecx
        mem.code_len = 2u;
        assert(b.register_mmio(UINT64_C(0xfee00000), 0x1000u, &dev, &kIoDevOps));

        syle::vcpu vc{0u, hw};
        assert(vc.init(0u, syle::cpu_role::bsp));
        vc.bind_guest_mem_sink({&mem, read_gva_cb, nullptr, prepare_write_gva_cb});
        hw.regs.rip = 0x1000u;
        hw.regs.rax = UINT64_C(0xfee00020);
        hw.regs.rcx = 0xdeadbeefu;
        hw.next_exit.reason = syle::exit_reason::mmio;
        hw.next_exit.guest_phys = UINT64_C(0xfee00020);
        hw.next_exit.qual = 2u;

        dev.reject_mmio = true;
        syle::hv_exit ex{};
        assert(vc.step_once(0u, 100u, b, irq, ex) == syle::exit_act::fault);
        assert(!vc.faulted() && hw.regs.rip == 0x1000u && dev.mmio_calls == 1u);

        dev.reject_mmio = false;
        assert(vc.step_once(0u, 200u, b, irq, ex) == syle::exit_act::cont);
        assert(!vc.faulted() && hw.regs.rip == 0x1002u && dev.last_mmio_val == 0xdeadbeefu);

        // A normal MOVSB prepares its RAM destination before the device read.
        mem.code[0] = 0xa4u;
        mem.code_len = 1u;
        mem.data[1] = 0xc7u;
        hw.regs.rip = mem.code_base;
        hw.regs.rsi = hw.next_exit.guest_phys;
        hw.regs.rdi = mem.data_base;
        hw.next_exit.qual = 1u;
        dev.last_mmio_val = 0x5au;
        dev.prepare_calls = &mem.prepare_calls;
        const unsigned mmio_before = dev.mmio_calls;
        const unsigned prepare_before = mem.prepare_calls;
        assert(vc.step_once(0u, 300u, b, irq, ex) == syle::exit_act::cont);
        assert(!vc.faulted() && dev.mmio_calls == mmio_before + 1u &&
               mem.prepare_calls == prepare_before + 1u && dev.prepares_at_mmio == prepare_before + 1u);
        assert(hw.regs.rip == mem.code_base + 1u && hw.regs.rsi == hw.next_exit.guest_phys + 1u &&
               hw.regs.rdi == mem.data_base + 1u && mem.data[0] == 0x5au && mem.data[1] == 0xc7u);
        assert(b.try_close_all());
    }

    // 4. Pure-state staged scalar PIO (stage -> set_regs -> publish) & zero-count REP STOSB/MOVSB
    {
        struct staged_pure_dev {
            const normal_mock_hvcpu *cpu{};
            uint64_t rip_before{};
            unsigned writes_before{};
            unsigned stage_calls{};
            uint8_t live_reg{0x22u};
            uint8_t pending_reg{0u};
            bool staged_active{};
            unsigned publish_calls{};
        } sdev{};

        normal_mock_hvcpu hw{};
        setup_64bit_sregs(hw.sregs);
        syle::bus b{};
        syle::virq irq{};
        syle::dev_ops ops{};
        ops.pio_stage = [](void *c, uint16_t, uint8_t w, bool wr, uint64_t &val, uint64_t &tx_id) noexcept {
            auto &d = *static_cast<staged_pure_dev *>(c);
            if (w != 1u || d.staged_active)
                return syle::io_status::rejected;
            assert(d.cpu && d.cpu->regs.rip == d.rip_before && d.cpu->set_regs_calls == d.writes_before);
            assert(d.live_reg == 0x22u && d.stage_calls == 0u);
            ++d.stage_calls;
            d.pending_reg = wr ? static_cast<uint8_t>(val & 0xffu) : d.live_reg;
            if (!wr)
                val = d.live_reg;
            d.staged_active = true;
            tx_id = 1u;
            return syle::io_status::ok;
        };
        ops.pio_commit = [](void *c, uint64_t tx_id, bool publish) noexcept {
            auto &d = *static_cast<staged_pure_dev *>(c);
            assert(d.staged_active && tx_id == 1u && publish);
            assert(d.cpu && d.cpu->regs.rip == d.rip_before + 1u &&
                   d.cpu->set_regs_calls == d.writes_before + 1u);
            assert(d.live_reg == 0x22u && d.stage_calls == 1u && d.publish_calls == 0u);
            d.live_reg = d.pending_reg;
            ++d.publish_calls;
            d.staged_active = false;
        };
        assert(b.register_pio(0x3f8u, 1u, &sdev, &ops));

        syle::vcpu vc{0u, hw};
        assert(vc.init(0u, syle::cpu_role::bsp));
        hw.regs.rip = 0x1000u;
        hw.regs.rax = 0x99u;
        hw.next_exit.reason = syle::exit_reason::io;
        hw.next_exit.insn_len = 1u;
        hw.next_exit.qual = (UINT64_C(0x3f8) << 16);  // 1-byte OUT
        sdev.cpu = &hw;
        sdev.rip_before = hw.regs.rip;
        sdev.writes_before = hw.set_regs_calls;

        syle::hv_exit ex{};
        assert(vc.step_once(0u, 100u, b, irq, ex) == syle::exit_act::cont);
        assert(!vc.faulted() && !sdev.staged_active && sdev.live_reg == 0x99u &&
               sdev.stage_calls == 1u && sdev.publish_calls == 1u && hw.regs.rip == 0x1001u);

        // Zero-count REP STOSB & REP MOVSB advance RIP with 0 device accesses
        mock_io_dev mdev{};
        mock_guest_mem mem{};
        assert(b.register_mmio(UINT64_C(0xfee00000), 0x1000u, &mdev, &kIoDevOps));
        vc.bind_guest_mem_sink({&mem, read_gva_cb, nullptr, prepare_write_gva_cb});

        mem.code[0] = 0xf3u;
        mem.code[1] = 0xaau;  // REP STOSB
        mem.code_len = 2u;
        hw.regs.rip = 0x1000u;
        hw.regs.rcx = 0u;
        hw.next_exit.reason = syle::exit_reason::mmio;
        hw.next_exit.guest_phys = UINT64_C(0xfee00020);
        hw.next_exit.qual = 2u;
        assert(vc.step_once(0u, 200u, b, irq, ex) == syle::exit_act::cont);
        assert(!vc.faulted() && mdev.mmio_calls == 0u && mem.prepare_calls == 0u && hw.regs.rip == 0x1002u);

        mem.code[0] = 0xf3u;
        mem.code[1] = 0xa4u;  // REP MOVSB
        hw.regs.rip = 0x1000u;
        hw.regs.rcx = 0u;
        hw.next_exit.qual = 1u;
        assert(vc.step_once(0u, 300u, b, irq, ex) == syle::exit_act::cont);
        assert(!vc.faulted() && mdev.mmio_calls == 0u && mem.prepare_calls == 0u && hw.regs.rip == 0x1002u);

        // CR4 write (PGE allowed; VMXE without nested injects #GP(0)) and CR4 read (shadow hides VMXE).
        hw.sregs.cr4 = UINT64_C(0x2080); // PGE | hidden VMXE
        hw.regs.rip = 0x2000u;
        hw.regs.rax = UINT64_C(0x0080); // MOV CR4, RAX (PGE only)
        hw.next_exit = {};
        hw.next_exit.reason = syle::exit_reason::cr_access;
        hw.next_exit.qual = 4u; // cr_num=4, acc=0 (write), gpr=0 (RAX)
        hw.next_exit.insn_len = 3u;
        assert(vc.step_once(0u, 350u, b, irq, ex) == syle::exit_act::cont);
        assert(hw.sregs.cr4 == UINT64_C(0x0080) && hw.regs.rip == 0x2003u);

        hw.sregs.cr4 = UINT64_C(0x2080); // Simulate VMX-forced VMXE bit in hardware CR4
        hw.regs.rbx = 0u;
        hw.next_exit.qual = 4u | (1u << 4) | (3u << 8); // cr_num=4, acc=1 (read), gpr=3 (RBX)
        assert(vc.step_once(0u, 360u, b, irq, ex) == syle::exit_act::cont);
        assert(hw.regs.rbx == UINT64_C(0x0080) && hw.regs.rip == 0x2006u);

        hw.regs.rax = UINT64_C(0x2080); // Attempt to set CR4.VMXE when !nested_backed() -> #GP(0)
        hw.event_calls = 0u;
        hw.next_exit.qual = 4u; // cr_num=4, acc=0 (write), gpr=0 (RAX)
        assert(vc.step_once(0u, 370u, b, irq, ex) == syle::exit_act::cont);
        assert(hw.event_calls == 1u && hw.last_event.type == syle::event_type::hw_exception &&
               hw.last_event.vector == 13u && hw.last_event.has_error_code && hw.last_event.error_code == 0u &&
               hw.regs.rip == 0x2006u);

        // TPR threshold exit -> TPR lowered -> pending IRQ injected on next step; IF=0 requests IRQ window.
        irq.admit_cpu(0u);
        auto *apic = irq.lapic(0u);
        assert(apic != nullptr);
        apic->reset(0u, true);
        assert(vc.bind_vlapic(apic));
        hw.regs.rflags = UINT64_C(0x202); // IF=1
        apic->set_tpr(0xd0u);
        assert(apic->inject(0xd1u, syle::vlapic::mode_fixed_edge));
        hw.event_calls = 0u;
        hw.vtpr = 0xc0u; // Guest lowers CR8 below 0xD during this run, triggering tpr_below_threshold
        hw.next_exit = {};
        hw.next_exit.reason = syle::exit_reason::tpr_below_threshold;
        assert(vc.step_once(0u, 400u, b, irq, ex) == syle::exit_act::cont);
        assert(hw.last_tpr_threshold == 0xdu && hw.event_calls == 0u && apic->tpr() == 0xc0u);

        // Next step: TPR is now 0xC0 < 0xD1 -> 0xD1 is injected and threshold drops to 0.
        hw.next_exit = {};
        hw.next_exit.reason = syle::exit_reason::preemption_timer;
        assert(vc.step_once(0u, 410u, b, irq, ex) == syle::exit_act::cont);
        assert(hw.event_calls == 1u && hw.last_event.type == syle::event_type::ext_irq &&
               hw.last_event.vector == 0xd1u && hw.last_tpr_threshold == 0u);
        apic->eoi();

        // IF=0 with pending 0xD2 -> must request IRQ window and not inject.
        hw.regs.rflags = UINT64_C(0x2); // IF=0
        hw.event_calls = 0u;
        hw.last_irq_window = false;
        assert(apic->inject(0xd2u, syle::vlapic::mode_fixed_edge));
        assert(vc.step_once(0u, 420u, b, irq, ex) == syle::exit_act::cont);
        assert(hw.event_calls == 0u && hw.last_irq_window);

        // AEOI belongs to the accepted event, not to an attempted injection.
        apic->reset();
        hw.vtpr = 0;
        hw.regs.rflags = 0x202;
        hw.event_busy = true;
        assert(apic->inject_pic(0x2b, true));
        assert(vc.step_once(0u, 430u, b, irq, ex) == syle::exit_act::cont);
        uint8_t pending{};
        assert(hw.event_calls == 1 && apic->peek_irq(pending) && pending == 0x2b && !apic->ppr());
        hw.event_busy = false;
        assert(vc.step_once(0u, 440u, b, irq, ex) == syle::exit_act::cont);
        assert(hw.event_calls == 2 && hw.last_event.vector == 0x2b && !apic->peek_irq(pending) && !apic->ppr());
        assert(apic->inject_pic(0x2b, true));
        assert(vc.step_once(0u, 450u, b, irq, ex) == syle::exit_act::cont);
        assert(hw.event_calls == 3 && hw.last_event.vector == 0x2b && !apic->ppr());
        assert(b.try_close_all());
    }

    test_cpuid_lapic_reload();
    test_custom_plat_conf_lapic_base();
    std::puts("vcpu_io_normal: PIO, MOVSB, ordered staging, zero-count REP & CPUID.15 LAPIC wakeup PASS");
    return 0;
}
