#include <cassert>
#include <cstdio>
#include <cstring>

#include "../hv/vmx/vmx_backend.hpp"
#include "../vmm.hpp"
#include "../vm/bus_binding.hpp"
#include "../vm/devices/pt_device.hpp"

namespace {
    using namespace syle;
    constexpr auto ok = hv_status::ok;
    constexpr uint16_t port = 0x3f8;
    constexpr uint64_t bar = 0xfd000000;

    // No ordinary owner API can forge or release the upper VM's leases.
    template <class T>
    concept public_borrow = requires(T &owner, vm &holder, hvm::memory_view &mmu) {
        owner.borrow_mmu(mmu);
    } || requires(T &owner, vm &holder, hvm::memory_view &mmu) {
        owner.borrow_memory_locked(holder, nullptr, mmu);
    };
    template <class T>
    concept public_return = requires(T &owner, vm &holder) {
        owner.return_mmu();
    } || requires(T &owner, vm &holder) {
        owner.return_memory_locked(holder);
    };
    template <class T>
    concept public_attach = requires(T &owner, vm &holder, hvcpu &cpu) {
        owner.attach_cpu(0u, cpu);
    } || requires(T &owner, vm &holder, hvcpu &cpu) {
        owner.attach_cpu_locked(holder, 0u, cpu);
    };
    template <class T>
    concept public_detach = requires(T &owner, vm &holder, hvcpu &cpu) {
        owner.detach_cpu(0u, cpu);
    } || requires(T &owner, vm &holder, hvcpu &cpu) {
        owner.detach_cpu_locked(holder, 0u, cpu);
    };
    static_assert(!public_borrow<hvm> && !public_return<hvm>);
    static_assert(!public_attach<hvm> && !public_detach<hvm>);

    // Exercise the actual managed mappings and hvcpu_impl locking / slot
    // lifecycle. Script CPU exits only; no instruction enters a real Guest.
    struct scripted : vmx::backend {
        struct cpu_state {
            hv_gprs regs{};
            hv_sregs sregs{};
            hv_cpu_controls controls{};
        };
        static inline hv_exit next{};
        static inline bool reject_writeback{};
        static inline uint64_t last_cpu_root{};
        static inline unsigned entries{}, register_writes{}, scalar_commits{};
        static inline void (*on_entry)() noexcept {};

        static hv_status probe(hv_caps &caps) noexcept {
            caps.vendor = hv_vendor::intel_vmx;
            caps.phys_addr_bits = 48u;
            caps.has_ept_npt = true;
            return ok;
        }
        static hv_status cpu_init(cpu_state &s, uint32_t, uint64_t token) noexcept {
            assert(token);
            last_cpu_root = token & ~UINT64_C(0xfff);
            s.sregs.efer = 0x400;
            s.sregs.cs.attr = 0x2000;
            return ok;
        }
        static hv_status cpu_destroy(cpu_state &) noexcept { return ok; }
        static hv_status cpu_bind(cpu_state &, uint32_t) noexcept { return ok; }
        static hv_status cpu_unbind(cpu_state &) noexcept { return ok; }
        static hv_status cpu_get_regs(cpu_state &s, hv_gprs &out) noexcept { out = s.regs; return ok; }
        static hv_status cpu_set_regs(cpu_state &s, const hv_gprs &r) noexcept {
            if (reject_writeback)
                return hv_status::hw_fault;
            ++register_writes;
            s.regs = r;
            return ok;
        }
        static hv_status cpu_commit_scalar_pio(cpu_state &s, uint64_t rip, uint64_t rax) noexcept {
            if (reject_writeback)
                return hv_status::hw_fault;
            ++scalar_commits;
            s.regs.rip = rip;
            s.regs.rax = rax;
            return ok;
        }
        static hv_status cpu_get_sregs(cpu_state &s, hv_sregs &out) noexcept { out = s.sregs; return ok; }
        static hv_status cpu_set_sregs(cpu_state &s, const hv_sregs &r) noexcept { s.sregs = r; return ok; }
        static hv_status cpu_get_msr(cpu_state &, uint32_t, uint64_t &) noexcept { return hv_status::unsupported; }
        static hv_status cpu_set_msr(cpu_state &, uint32_t, uint64_t) noexcept { return hv_status::unsupported; }
        static hv_status cpu_set_controls(cpu_state &s, const hv_cpu_controls &in) noexcept {
            s.controls = in;
            return ok;
        }
        static hv_status cpu_inject_event(cpu_state &, const hv_event &) noexcept { return ok; }
        static hv_status cpu_request_irq_window(cpu_state &, bool) noexcept { return ok; }
        static hv_status cpu_run(cpu_state &s, hv_exit &out) noexcept {
            assert(s.controls.intercept_io);
            ++entries;
            if (on_entry)
                on_entry();
            out = next;
            return ok;
        }
    };

    struct pages {
        alignas(4096) uint64_t table[8][512]{};
        unsigned used{};
        bool detached{true};
        void (*on_lookup)(void *) noexcept {};
        void *lookup_ctx{};

        static uint64_t *lookup(void *ctx, uint64_t pa) noexcept {
            auto &p = *static_cast<pages *>(ctx);
            if (const auto check = p.on_lookup) {
                p.on_lookup = nullptr;
                check(p.lookup_ctx);
            }
            for (unsigned i = 0; i < p.used; ++i)
                if (reinterpret_cast<uint64_t>(p.table[i]) == pa)
                    return p.table[i];
            return nullptr;
        }
        void open(hv &host, hvm &domain) noexcept {
            const stage2_table_ops tables{
                this, [](void *ctx, unsigned, uint64_t) noexcept {
                    auto &p = *static_cast<pages *>(ctx);
                    assert(p.used < 8);
                    std::memset(p.table[p.used], 0, sizeof(p.table[p.used]));
                    return reinterpret_cast<uint64_t>(p.table[p.used++]);
                }, lookup, [](void *ctx, uint64_t pa) noexcept { return lookup(ctx, pa) != nullptr; },
            };
            const stage2_control_ops control{
                this, [](void *) noexcept { return true; },
                [](void *, uint64_t) noexcept { return true; },
                [](void *ctx) noexcept { return static_cast<pages *>(ctx)->detached; },
                [](void *ctx) noexcept { static_cast<pages *>(ctx)->used = 0; return true; },
            };
            assert(host.make_vm(domain, {.intercept_io = true}) == ok);
            assert(host.make_vm(domain, {}) == hv_status::busy);
            assert(domain.make_cpu(0) == hv_status::invalid_state);
            assert(domain.init_memory(48, tables, control) == ok);
        }
    };

    struct device {
        uint64_t data{};
        unsigned calls{};
        vcpu *stop_during_io{};

        static bool access(void *ctx, uint64_t, uint8_t, bool write, uint64_t &val) noexcept {
            auto &d = *static_cast<device *>(ctx);
            ++d.calls;
            if (d.stop_during_io) {
                d.stop_during_io->request_stop();
                assert(!d.stop_during_io->quiescent() && !d.stop_during_io->stopped());
            }
            if (write)
                d.data = val;
            else
                val = d.data;
            return true;
        }
        void bind(bus &b) noexcept {
            static constexpr dev_ops ops{
                [](void *p, uint16_t addr, uint8_t width, bool wr, uint64_t &v) noexcept {
                    return access(p, addr, width, wr, v);
                }, access, nullptr, nullptr,
            };
            assert(b.register_pio(port, 4, this, &ops));
            assert(b.register_mmio(bar, 8, this, &ops));
        }
    };

    hv_gprs regs_of(hvcpu &cpu) {
        hv_gprs regs{};
        assert(cpu.get_regs(regs) == ok);
        return regs;
    }

    void pio(bool write, uint8_t width) {
        scripted::next = {};
        scripted::next.reason = exit_reason::io;
        scripted::next.insn_len = 2;
        scripted::next.qual = (uint64_t{port} << 16) | (write ? 0u : 8u) | (width - 1u);
        // The supplied mock frame is coherent by construction.
        scripted::next.valid_fields = kHvExitValidQual | kHvExitValidInsnLen | kHvExitValidScalarPioRegs;
    }

    struct code {
        uint8_t bytes[15]{};
        static bool read(void *ctx, uint64_t, void *out, size_t len, const hv_sregs &) noexcept {
            std::memcpy(out, static_cast<code *>(ctx)->bytes, len);
            return true;
        }
    };

    void tickets(hvm &a, hvm &b) {
        auto &first = *a.cpu(0);
        auto &other = *b.cpu(0);
        hv_exit x{}, y{};
        assert(first.bind_pcpu(0) == ok && other.bind_pcpu(1) == ok);
        pio(false, 2);
        assert(first.run(x) == ok && other.run(y) == ok);
        assert(x.io.kind == hv_io_kind::pio && x.io.width == 2 && x.io.port == port && !x.io.write);
        assert(x.io.id != y.io.id);
        const auto ticket = x.io.id;
        const unsigned before = scripted::entries;
        assert(first.run(x) == hv_status::busy);
        assert(first.run_with_enter(x, nullptr) == hv_status::busy);
        assert(scripted::entries == before);
        assert(other.complete_io(ticket, {hv_io_outcome::ok, 0xff}) == hv_status::invalid_arg);
        assert(other.io_pending() && first.io_pending());
        assert(first.set_regs({}) == hv_status::busy);
        assert(first.complete_io(ticket, {hv_io_outcome::ok, 0x123456}) == ok);
        assert(first.complete_io(ticket, {}) == hv_status::invalid_arg);
        assert(regs_of(first).rax == 0x3456 && regs_of(first).rip == 2);
        assert(other.complete_io(y.io.id, {hv_io_outcome::rejected}) == ok);
        assert(regs_of(other).rip == 0);
        assert(first.run(x) == ok);
        assert(first.complete_io(ticket, {}) == hv_status::invalid_arg);
        assert(first.complete_io(x.io.id, {hv_io_outcome::rejected}) == ok);

        // A recycled slot must not recognize its previous CPU's ticket.
        assert(a.make_cpu(1) == ok);
        assert(a.cpu(1)->bind_pcpu(2) == ok && a.cpu(1)->run(y) == ok);
        assert(a.destroy_cpu(1) == hv_status::busy);
        const auto old = y.io.id;
        assert(a.cpu(1)->complete_io(old, {hv_io_outcome::rejected}) == ok);
        assert(a.destroy_cpu(1) == ok && a.make_cpu(1) == ok);
        assert(a.cpu(1)->bind_pcpu(2) == ok && a.cpu(1)->run(y) == ok);
        assert(a.cpu(1)->complete_io(old, {}) == hv_status::invalid_arg);
        assert(a.cpu(1)->complete_io(y.io.id, {hv_io_outcome::rejected}) == ok);
        assert(a.destroy_cpu(1) == ok);
    }

    void ordinary_serial_pio_completion() {
        struct serial_cpu final : hvcpu {
            hv_gprs regs{};
            hv_exit exit{};
            unsigned commits{};
            hv_status run(hv_exit &out) noexcept override {
                out = exit;
                return ok;
            }
            hv_status get_regs(hv_gprs &out) const noexcept override {
                out = regs;
                return ok;
            }
            hv_status set_regs(const hv_gprs &in) noexcept override {
                regs = in;
                ++commits;
                return ok;
            }
        } cpu;

        constexpr uint16_t ordinary_port = 0x2f8u;
        constexpr uint64_t original_rax = UINT64_C(0x123456789abcdef0);
        cpu.regs.rax = original_rax;
        cpu.regs.rip = 0x100u;
        cpu.exit.reason = exit_reason::io;
        cpu.exit.insn_len = 2u;
        cpu.exit.qual = (uint64_t{ordinary_port} << 16) | 8u | 1u; // 16-bit IN.
        hv_exit out{};
        assert(cpu.run_with_io(out) == ok && out.io.kind == hv_io_kind::pio && cpu.io_pending());
        assert(!out.io.write && out.io.width == 2u && out.io.port == ordinary_port);
        assert(cpu.complete_io(out.io.id, {hv_io_outcome::ok, 0x41u}) == ok);
        assert(cpu.regs.rax == ((original_rax & ~UINT64_C(0xffff)) | 0x41u));
        assert(cpu.regs.rip == 0x102u && cpu.commits == 1u && !cpu.io_pending());

        cpu.exit.qual = (uint64_t{ordinary_port} << 16) | 3u; // 32-bit OUT.
        assert(cpu.run_with_io(out) == ok && out.io.kind == hv_io_kind::pio && cpu.io_pending());
        assert(out.io.write && out.io.width == 4u && out.io.value == cpu.regs.rax);
        const auto prior = cpu.regs.rax;
        assert(cpu.complete_io(out.io.id, {hv_io_outcome::ok, 0u}) == ok);
        assert(cpu.regs.rax == prior && cpu.regs.rip == 0x104u && cpu.commits == 2u && !cpu.io_pending());
        std::puts("HVCPU serial scalar PIO: ordinary IN/OUT share the completion bridge PASS");
    }

    void ordinary_cpu_ownership() {
        hv host;
        hvm domain;
        pages pt;
        assert(host.init_backend<scripted>({}) == ok);
        pt.open(host, domain);
        vm upper;
        assert(upper.bind_memory(domain, &upper) && upper.memory()->pub());

        constexpr uint32_t last = hvm::kMaxCpus - 1u;
        assert(domain.make_cpu(0u) == ok && domain.make_cpu(last) == ok);
        auto *first = domain.cpu(0u);
        auto *edge = domain.cpu(last);
        assert(first && edge && first != edge && domain.active_cpus() == 2u);
        assert(reinterpret_cast<uintptr_t>(first) % 64u == 0 && reinterpret_cast<uintptr_t>(edge) % 64u == 0);
        assert(upper.create_cpu(0u, *first));
        assert(domain.destroy_cpu(0u) == hv_status::busy);  // Joined CPU still owned by the VM wrapper.
        assert(edge->bind_pcpu(1u) == ok);
        pio(false, 1u);
        hv_exit ex{};
        assert(edge->run(ex) == ok && ex.io.kind == hv_io_kind::pio && ex.io.width == 1u);
        assert(edge->complete_io(ex.io.id, {hv_io_outcome::ok, 0x41}) == ok);
        assert(regs_of(*edge).rax == 0x41 && regs_of(*edge).rip == 2u);
        assert(domain.destroy_cpu(last) == ok && domain.cpu(last) == nullptr);
        assert(domain.make_cpu(last) == ok && domain.active_cpus() == 2u);
        assert(regs_of(*domain.cpu(last)).rip == 0u);
        assert(domain.destroy_cpu(last) == ok);
        assert(upper.destroy_cpu(0u) && domain.destroy_cpu(0u) == ok && domain.active_cpus() == 0u);
        assert(upper.memory()->try_close() && upper.unbind_memory() && domain.close() == ok);
        assert(host.active_mems() == 0u);
        host.shutdown_backend();
        std::puts("HVM fixed CPU membership: final slot, VM pin, scalar PIO, reuse and close PASS");
    }

    void managed_binding() {
        static constexpr guest_backend backend{
            [](void *, uint64_t) { return 0; }, [](void *) { return 0; },
            [](void *) { return 0; }, [](void *) { return 0; }, nullptr, nullptr, nullptr,
        };
        const hv_instance_service drain{[](void *) noexcept -> int { return 0; }};
        const hv_instance_service absent{};
        vmm manager{};
        assert(manager.initialize(1u, &backend, nullptr, nullptr, nullptr));
        assert(manager.init_hv_backend<scripted>({}) == ok);
        hvm owner;
        pages pt;
        hv foreign;
        assert(foreign.init_backend<scripted>({}) == ok);
        pt.open(foreign, owner);
        memory_binding_hooks hooks{};
        hooks.tag = &owner;
        hooks.context = &pt;
        hooks.domain = &owner;
        const void *provider{};
        // A guest domain belongs to its creating HV; another VMM cannot adopt
        // it. Releasing it permits ordinary reuse by the intended owner.
        assert(!manager.attach_memory({}, &pt, &drain, hooks, &provider));
        assert(!manager.memory() && !manager.domain() && !provider && owner.bound_to(foreign));
        assert(owner.close() == ok);
        foreign.shutdown_backend();
        pt.open(manager.arch(), owner);
        assert(!manager.attach_memory({}, &pt, &absent, hooks, &provider));
        assert(!manager.memory() && !manager.domain() && !provider);
        auto *memory = manager.attach_memory({}, &pt, &drain, hooks, &provider);
        assert(memory && memory->pub() && manager.domain() == &owner && provider == &manager.arch());
        assert(owner.make_cpu(0) == ok && manager.create_cpu(0, *owner.cpu(0)));
        assert(!manager.detach_memory(&owner) && owner.destroy_cpu(0) == hv_status::busy);
        assert(manager.destroy_cpu(0) && owner.destroy_cpu(0) == ok);
        assert(memory->try_close() && manager.detach_memory(&owner) && !manager.domain());
        assert(owner.close() == ok && manager.shutdown() == 0);
    }

    void static_aperture() {
        struct staged_device {
                uint32_t value{0x10203040u}, staged{};
                bool cpu_done{};
                unsigned dispatches{}, closes{};

                static bool mmio(void *p, uint64_t gpa, uint8_t width, bool write, uint64_t &in) noexcept {
                    auto &d = *static_cast<staged_device *>(p);
                    assert(gpa == bar && width == 4u && write && !d.cpu_done);
                    d.staged = static_cast<uint32_t>(in);
                    ++d.dispatches;
                    return true;
                }
                static bool close(void *p) noexcept {
                    ++static_cast<staged_device *>(p)->closes;
                    return true;
                }
        } dev;
        static constexpr dev_ops ops{.mmio = staged_device::mmio, .try_close = staged_device::close};
        hv host;
        hvm domain;
        pages backing;
        vm upper;
        assert(host.init_backend<scripted>({}) == ok);
        backing.open(host, domain);
        assert(upper.bind_memory(domain, &upper));
        auto *mem = upper.memory();
        const mem_region trap{bar, 4096u, region_kind::mmio, 0u, 6u, {backing_kind::trapped}, false};
        assert(mem->add(trap) && mem->pub());
        assert(domain.make_cpu(0) == ok);
        auto &member = *domain.cpu(0);
        assert(upper.create_cpu(0, member));
        auto &b = upper.dev_bus();
        assert(b.register_device(&dev, &ops));
        assert(b.register_static_mmio(bar, 4u, &dev, &ops));
        assert(b.register_static_mmio(bar + 4u, 4u, &dev, &ops));
        assert(b.mmio_count() == 2u);

        uint64_t legacy_value = 0xaabbccddu;
        assert(!b.mmio(bar, 4u, true, legacy_value) && dev.dispatches == 0u);
        using status = vm::static_mmio_status;
        const auto record = [](void *arg, vm::static_mmio_access &) noexcept {
            *static_cast<bool *>(arg) = true;
            return false;
        };
        bool ran = false;
        // Two adjacent registrations are not a single covering route.
        assert(upper.with_static_mmio(member, bar, 8u, true, &ran, record) == status::unavailable);
        assert(!ran && !dev.dispatches);
        vm_detail::bus_binding legacy{};
        assert(legacy.bind(b));
        assert(upper.with_static_mmio(member, bar, 4u, true, &ran, record) == status::unavailable);
        assert(!ran && legacy.unbind(b));

        struct context {
                vm &guest;
                hvm &domain;
                staged_device &device;
                const dev_ops &dev;
                const vm_detail::bus_binding &legacy;
        } ctx{upper, domain, dev, ops, legacy};
        const auto once = [](void *p, vm::static_mmio_access &route) noexcept {
            auto &c = *static_cast<context *>(p);
            auto &bus = c.guest.dev_bus();
            auto *mem = c.guest.memory();
            // Stage a harmless synthetic device register write.
            uint64_t input = 0xaabbccddu;
            assert(route.transfer(input));
            assert(!route.transfer(input) && c.device.dispatches == 1u);
            assert(c.device.value == 0x10203040u && c.device.staged == 0xaabbccddu);
            assert(!mem->remove(bar) && !mem->try_close() && !mem->suspend() && mem->ready());
            assert(!bus.unregister_mmio(bar, 4u, &c.device));
            assert(!bus.unregister_device(&c.device, &c.dev));
            assert(!bus.try_close_all() && c.device.closes == 0u);
            assert(!c.legacy.bind(bus));
            assert(!c.guest.destroy_cpu(0) && !c.guest.unbind_memory());
            // Management can retry normal CPU lifecycle operations after its
            // synchronous client returns; it must not wait inside the lease.
            assert(c.domain.make_cpu(1) == hv_status::busy);
            assert(c.domain.destroy_cpu(1) == hv_status::busy);
            assert(c.domain.close() == hv_status::busy);
            // Model the CPU completing. The lease must remain held through
            // publication, not merely while the device transfer is executing.
            c.device.cpu_done = true;
            assert(!bus.unregister_mmio(bar, 4u, &c.device) && !mem->remove(bar));
            c.device.value = c.device.staged;
            return true;
        };
        assert(upper.with_static_mmio(member, bar, 4u, true, &ctx, once) == status::ok);
        assert(dev.cpu_done && dev.value == 0xaabbccddu && dev.dispatches == 1u);

        // Normal join/departure and resource closure after the borrowed scope.
        assert(domain.make_cpu(1) == ok && domain.active_cpus() == 2u);
        assert(upper.create_cpu(1, *domain.cpu(1)));
        assert(domain.destroy_cpu(1) == hv_status::busy);
        assert(upper.destroy_cpu(1) && domain.destroy_cpu(1) == ok && domain.active_cpus() == 1u);
        assert(b.unregister_mmio(bar, 4u, &dev));
        assert(b.unregister_mmio(bar + 4u, 4u, &dev));
        assert(b.try_close_all() && dev.closes == 1u);
        assert(upper.destroy_cpu(0) && domain.destroy_cpu(0) == ok);
        assert(mem->remove(bar) && mem->try_close() && upper.unbind_memory());
        assert(domain.close() == ok);
        host.shutdown_backend();
        std::puts("Static MMIO aperture: full width, pinned HVM members through publish, ordinary rejoin PASS");
    }

    void staged_m2_pio(vm &guest, hvcpu &cpu) {
        static constexpr uint16_t fixture_port = 0x2f8;
        static constexpr uint64_t old_rip = 0x4000u, old_rax = UINT64_C(0x123456789abcde11);
        static constexpr uint64_t old_rsp = 0x7000u, old_flags = 0x202u;
        static constexpr uint8_t input = 0x73u;
        struct ledger {
                hvcpu &hw;
                const vcpu &upper_cpu;
                unsigned baseline_writes, baseline_commits;
                unsigned submissions{}, publications{};
                bool reject{true};
                uint8_t staged{}, visible{};
        };
        hv_gprs initial = regs_of(cpu);
        initial.rax = old_rax;
        initial.rip = old_rip;
        initial.rsp = old_rsp;
        initial.rflags = old_flags;
        assert(cpu.set_regs(initial) == ok);
        ledger d{cpu, *guest.cpu(0), scripted::register_writes, scripted::scalar_commits};
        static constexpr dev_ops ops{
            .pio_stage = [](void *p, uint16_t addr, uint8_t width, bool write, uint64_t &value,
                            uint64_t &token) noexcept {
                auto &s = *static_cast<ledger *>(p);
                assert(addr == fixture_port && width == 1u && !write && value == old_rax);
                assert(s.hw.io_pending() && !s.upper_cpu.quiescent());
                assert(scripted::register_writes == s.baseline_writes && scripted::scalar_commits == s.baseline_commits);
                assert(!s.visible && !s.publications);
                ++s.submissions;
                if (s.reject)
                    return io_status::rejected;
                s.staged = input;
                value = s.staged;
                token = 1u;
                return io_status::ok;
            },
            .pio_commit = [](void *p, uint64_t token, bool publish) noexcept {
                auto &s = *static_cast<ledger *>(p);
                assert(token == 1u && publish && !s.hw.io_pending() && !s.upper_cpu.quiescent());
                const auto regs = regs_of(s.hw);
                assert(scripted::register_writes == s.baseline_writes && scripted::scalar_commits == s.baseline_commits + 1u);
                assert(regs.rip == old_rip + 2u && regs.rax == ((old_rax & ~UINT64_C(0xff)) | input));
                assert(regs.rsp == old_rsp && regs.rflags == old_flags);
                assert(!s.visible);
                s.visible = s.staged;
                ++s.publications;
            },
        };
        auto &bus = guest.dev_bus();
        assert(bus.register_pio(fixture_port, 1u, &d, &ops));
        pio(false, 1u);
        scripted::next.qual = (uint64_t{fixture_port} << 16) | 8u;
        hv_exit exit{};
        // Exercise the missing-attestation interface, not a hardware failure.
        const auto confirmed = scripted::next.valid_fields;
        scripted::next.valid_fields &= ~kHvExitValidScalarPioRegs;
        assert(guest.step_cpu(0, 1, exit) == exit_act::fault);
        assert(exit.io.kind == hv_io_kind::none && !cpu.io_pending() && !guest.cpu(0)->faulted());
        assert(!d.submissions && !d.publications && !d.visible && scripted::scalar_commits == d.baseline_commits);
        assert(regs_of(cpu).rip == old_rip && regs_of(cpu).rax == old_rax);
        scripted::next.valid_fields = confirmed;
        assert(guest.step_cpu(0, 1, exit) == exit_act::fault); // A normal device decline, not a sticky fault.
        const auto rejected = regs_of(cpu);
        assert(!guest.cpu(0)->faulted() && !cpu.io_pending() && rejected.rip == old_rip && rejected.rax == old_rax);
        assert(d.submissions == 1u && d.publications == 0u && !d.visible);
        d.reject = false;
        assert(guest.step_cpu(0, 1, exit) == exit_act::cont);
        assert(d.submissions == 2u && d.publications == 1u && d.visible == input);
        assert(bus.unregister_pio(fixture_port, 1u, &d));
        std::puts("HVM + M2 scalar PIO: current-frame prerequisite, clean decline, narrow commit before publish PASS");
    }

    void memory_breakpoint_apertures() {
        constexpr uint64_t watched = 0x8000u, adjacent = 0xa000u;
        hv host;
        hvm a, b;
        pages pa, pb;
        vm upper_a, upper_b;
        assert(host.init_backend<scripted>({}) == ok);
        pa.open(host, a);
        pb.open(host, b);
        assert(upper_a.bind_memory_for_breakpoints(a, &upper_a));
        assert(b.make_cpu(0) == ok && !upper_b.bind_memory_for_breakpoints(b, &upper_b));
        assert(upper_b.bind_memory(b, &upper_b));
        auto &ma = *upper_a.memory();
        auto &mb = *upper_b.memory();
        assert(ma.map_ram(adjacent, {0x210000u, 4096u, nullptr}, 3, 6, false));
        assert(mb.map_ram(adjacent, {0x310000u, 4096u, nullptr}, 3, 6, false));
        assert(ma.pub() && mb.pub());
        uint64_t id{}, rejected = 123u;
        assert(b.set_brkpt(watched, 4096u, rejected) == hv_status::unsupported && !rejected);
        assert(b.rm_brkpt(1u) == hv_status::unsupported);
        assert(a.set_brkpt(watched + 1u, 4096u, rejected) == hv_status::invalid_arg && !rejected);
        assert(a.set_brkpt(adjacent, 4096u, rejected) == hv_status::invalid_arg && !rejected);
        assert(a.set_brkpt(watched, 8192u, id) == ok && id);
        assert(a.set_brkpt(watched + 4096u, 4096u, rejected) == hv_status::invalid_arg && !rejected);
        assert(!ma.map_ram(watched + 4096u, {0x211000u, 4096u, nullptr}, 3, 6, false));
        assert(!ma.find(watched) && ma.find(adjacent) && ma.ready());

        assert(a.make_cpu(0) == ok && a.make_cpu(1) == ok);
        auto &first = *a.cpu(0);
        auto &second = *a.cpu(1);
        auto &unwatched = *b.cpu(0);
        assert(upper_a.create_cpu(0, first) && upper_a.create_cpu(1, second));
        assert(unwatched.bind_pcpu(2) == ok);
        device untouched{};
        static constexpr dev_ops ops{.mmio = device::access};
        assert(upper_a.dev_bus().register_mmio(watched, 4096u, &untouched, &ops));
        code bytes{{0x8bu, 0x03u}}; // ordinary MOV in the legacy fixture, never decoded on a hit
        upper_a.cpu(0)->bind_guest_mem_sink({&bytes, code::read});
        auto *irq = upper_a.irq().lapic(0);
        assert(irq && irq->wr(vlapic::reg_svr, 0x1ffu) && irq->inject(0x40u, vlapic::mode_fixed_edge));
        assert(upper_a.irq().has_pending(0));
        struct configuration_step { vm &guest; bool retried{}; } during_config{upper_a};
        pa.lookup_ctx = &during_config;
        pa.on_lookup = [](void *raw) noexcept {
            auto &config = *static_cast<configuration_step *>(raw);
            hv_exit no_exit{};
            const auto entries = scripted::entries;
            assert(config.guest.step_cpu(0, 0, no_exit) == exit_act::retry);
            assert(no_exit.reason == exit_reason::none && scripted::entries == entries);
            assert(config.guest.irq().has_pending(0));
            config.retried = true;
        };
        uint64_t temporary{};
        assert(a.set_brkpt(0x18000u, 4096u, temporary) == ok && temporary && during_config.retried);
        assert(a.rm_brkpt(temporary) == ok && upper_a.irq().has_pending(0));
        constexpr uint64_t rip = 0x4000u;
        hv_gprs regs{};
        regs.rip = rip;
        assert(first.set_regs(regs) == ok && second.set_regs(regs) == ok);

        const auto set_exit = [](uint64_t gpa, hv_translated_data_kind direction) noexcept {
            scripted::next = {};
            scripted::next.reason = exit_reason::ept_npt_violation;
            scripted::next.guest_phys = gpa;
            scripted::next.valid_fields = kHvExitValidGuestPhys;
            scripted::next.translated_data_kind = direction;
        };
        static hvm *running_domain{};
        static uint64_t active_id{};
        running_domain = &a;
        active_id = id;
        scripted::on_entry = []() noexcept {
            uint64_t another{};
            assert(running_domain->rm_brkpt(active_id) == hv_status::busy);
            assert(running_domain->set_brkpt(0x18000u, 4096u, another) == hv_status::busy && !another);
        };
        set_exit(watched + 17u, hv_translated_data_kind::read);
        hv_exit ex{};
        assert(upper_a.step_cpu(0, 0, ex) == exit_act::memory_breakpoint);
        scripted::on_entry = nullptr;
        running_domain = nullptr;
        assert(ex.reason == exit_reason::memory_breakpoint && ex.memory_breakpoint.id == id &&
               ex.memory_breakpoint.guest_phys == watched + 17u &&
               ex.memory_breakpoint.access == hv_translated_data_kind::read);
        assert(!untouched.calls && regs_of(first).rip == rip && !first.io_pending());
        assert(!upper_a.irq().has_pending(0)); // Retry left delivery to this admitted step.
        assert(unwatched.run(ex) == ok && ex.reason == exit_reason::ept_npt_violation && !ex.memory_breakpoint.id);
        assert(mb.map_ram(watched, {0x311000u, 4096u, nullptr}, 3, 6, false) && mb.pub() && mb.find(watched));

        set_exit(watched + 4096u + 42u, hv_translated_data_kind::write);
        assert(upper_a.step_cpu(1, 1, ex) == exit_act::memory_breakpoint);
        assert(ex.memory_breakpoint.id == id && ex.memory_breakpoint.guest_phys == watched + 4096u + 42u &&
               ex.memory_breakpoint.access == hv_translated_data_kind::write);
        assert(regs_of(second).rip == rip && !second.io_pending());

        assert(a.rm_brkpt(id) == ok);
        assert(a.rm_brkpt(id) == hv_status::invalid_arg);
        assert(first.run(ex) == ok && ex.reason == exit_reason::ept_npt_violation && !ex.memory_breakpoint.id);
        // An ordinary unarmed access still reaches the existing upper device path.
        set_exit(watched + 17u, hv_translated_data_kind::read);
        scripted::next.qual = 1u;
        scripted::next.valid_fields |= kHvExitValidQual;
        untouched.data = 0x12345678u;
        assert(upper_a.step_cpu(0, 0, ex) == exit_act::cont && !ex.memory_breakpoint.id);
        assert(untouched.calls == 1u && regs_of(first).rax == 0x12345678u && regs_of(first).rip == rip + 2u);
        assert(ma.map_ram(watched + 4096u, {0x211000u, 4096u, nullptr}, 3, 6, false) && ma.pub());
        uint64_t next_id{};
        assert(a.set_brkpt(watched, 4096u, next_id) == ok && next_id != id);
        assert(a.rm_brkpt(id) == hv_status::invalid_arg);

        assert(upper_a.destroy_cpu(0) && upper_a.destroy_cpu(1));
        assert(a.destroy_cpu(0) == ok && a.destroy_cpu(1) == ok && b.destroy_cpu(0) == ok);
        assert(upper_a.dev_bus().try_close_all());
        assert(ma.try_close() && mb.try_close() && upper_a.unbind_memory() && upper_b.unbind_memory());
        assert(a.rm_brkpt(next_id) == hv_status::invalid_state);
        assert(a.close() == ok && b.close() == ok);
        host.shutdown_backend();
        std::puts("HVM memory breakpoints: explicit opt-in, retry keeps IRQ, two vCPUs, typed read/write, no device or RIP change, release PASS");
    }

    void legacy_mmio_and_pio(vm &guest, hvcpu &cpu, device &local) {
        hv_exit ex{};
        code bytes{};
        guest.cpu(0)->bind_guest_mem_sink({&bytes, code::read});
        auto next = [&](code insn, bool write) {
            bytes = insn;
            scripted::next = {};
            scripted::next.reason = exit_reason::ept_npt_violation;
            scripted::next.qual = write ? 2u : 1u;
            scripted::next.guest_phys = bar;
            scripted::next.valid_fields = kHvExitValidGuestPhys | kHvExitValidQual;
            assert(guest.step_cpu(0, 0, ex) == exit_act::cont);
            assert(ex.io.kind == hv_io_kind::none && !ex.io.id.cpu && !cpu.io_pending());
        };
        hv_gprs regs{};
        regs.rax = 0x1122334455667788;
        assert(cpu.set_regs(regs) == ok);
        next({{0x88, 0x23}}, true); // MOV [rbx], AH
        assert(local.data == 0x77 && regs_of(cpu).rip == 2);
        local.data = 0x9a;
        next({{0x8a, 0x23}}, false); // MOV AH, [rbx]
        assert(regs_of(cpu).rax == 0x1122334455669a88);
        next({{0x4c, 0x0f, 0xbe, 0x03}}, false); // MOVSX r8, byte [rbx]
        assert(regs_of(cpu).r8 == UINT64_C(0xffffffffffffff9a));
        next({{0x0f, 0xb6, 0x03}}, false); // MOVZX EAX, byte [rbx]
        assert(regs_of(cpu).rax == 0x9a);
        next({{0x48, 0xc7, 0x03, 0xff, 0xff, 0xff, 0xff}}, true);
        assert(local.data == UINT64_MAX && regs_of(cpu).rip == 18);
        local.stop_during_io = guest.cpu(0);
        pio(true, 1);
        assert(guest.step_cpu(0, 0, ex) == exit_act::cont && guest.cpu(0)->stopped());
        assert(local.data == 0x9a && guest.cpu(0)->resume());
        local.stop_during_io = nullptr;
        pio(false, 4);
        scripted::reject_writeback = true;
        const auto n = local.calls;
        assert(guest.step_cpu(0, 0, ex) == exit_act::fault);
        scripted::reject_writeback = false;
        assert(guest.step_cpu(0, 0, ex) == exit_act::fault);
        assert(local.calls == n + 1 && !cpu.io_pending() && cpu.run(ex) == hv_status::invalid_state);
    }
    // No hardware, interrupt routing, DMA or Guest execution. Run the
    // normal VMM grant/revoke contract against two VM-owned BAR registries.
    struct pt_host_fixture {
        vmm &manager;
        uint64_t read_value;
        pt_device device{};
        unsigned assigns{}, revokes{};
        bool hardware_owned{};
        static bool read(void *ctx, uint64_t, uint8_t, bool write, uint64_t &data) noexcept {
            if (write)
                return false;
            data = static_cast<pt_host_fixture *>(ctx)->read_value;
            return true;
        }
        static bool assign(void *ctx, uint16_t, uint8_t slot, uint16_t &irqs) noexcept {
            auto &p = *static_cast<pt_host_fixture *>(ctx);
            assert(!p.hardware_owned && slot == 0);
            static constexpr dev_ops ops{.mmio = read};
            auto &routes = p.manager.guest_bar_routes();
            assert(routes.begin(p.device, &p, ops));
            assert(!routes.begin(p.device, &p, ops));
            assert(routes.can_place(p.device, 0, 4096, false));
            assert(routes.expose(p.device, 0, 0x10000000, 4096, 0, false));
            assert(!routes.expose(p.device, 0, 0x20000000, 4096, 0, false)); // duplicate registration
            assert(!routes.reset_if_empty());
            p.hardware_owned = true;
            ++p.assigns;
            irqs = 1;
            return true;
        }
        static free_rc revoke(void *ctx, uint16_t, uint8_t slot) noexcept {
            auto &p = *static_cast<pt_host_fixture *>(ctx);
            assert(p.hardware_owned && slot == 0);
            const auto addr = p.device.bars[0].guest_base;
            auto &routes = p.manager.guest_bar_routes();
            assert(!routes.finish(p.device, false)); // no release before withdrawal
            assert(routes.withdraw(p.device));
            uint64_t data = 0;
            assert(!p.manager.bus_devs().mmio(addr, 4, false, data));
            assert(!routes.reset_if_empty()); // still holds a platform resource
            p.hardware_owned = false;
            assert(routes.finish(p.device, false));
            ++p.revokes;
            return free_rc::ok;
        }
    };

    void guest_bar_binding() {
        vmm a, b;
        pt_host_fixture left{a, 0x1234}, right{b, 0x5678};
        static constexpr dev_backend_ops ops{pt_host_fixture::assign, pt_host_fixture::revoke};
        assert(a.dev().bind_backend(ops, &left) && b.dev().bind_backend(ops, &right));
        const dev_desc allowed{.bdf = 0x0100, .cls = 0x010800, .flags = dev_desc::kFlagMsi | dev_desc::kFlagDma};
        assert(a.dev().reg(&allowed, 1) && b.dev().reg(&allowed, 1));
        pt_grant l{}, r{}, duplicate{};
        assert(a.dev().assign(1, allowed.bdf, l));
        assert(!a.dev().assign(1, allowed.bdf, duplicate) && left.assigns == 1);
        assert(b.dev().assign(1, allowed.bdf, r) && right.assigns == 1);
        const uint64_t gpa = left.device.bars[0].guest_base;
        assert(gpa != 0 && gpa == right.device.bars[0].guest_base);
        uint64_t data = 0;
        assert(a.bus_devs().mmio(gpa, 4, false, data) && data == left.read_value);
        assert(b.bus_devs().mmio(gpa, 4, false, data) && data == right.read_value);
        assert(a.dev().try_revoke(1, l) && left.revokes == 1 && !left.hardware_owned);
        assert(!a.bus_devs().mmio(gpa, 4, false, data));
        assert(b.bus_devs().mmio(gpa, 4, false, data) && data == right.read_value);
        assert(a.guest_bar_routes().reset_if_empty());
        assert(b.dev().try_revoke(1, r) && right.revokes == 1 && !right.hardware_owned);
        assert(b.guest_bar_routes().reset_if_empty());

        auto &owner = a.guest_bar_routes();
        auto &next_owner = b.guest_bar_routes();
        static constexpr dev_ops bar_ops{.mmio = pt_host_fixture::read};
        assert(owner.begin(left.device, &left, bar_ops));
        // An existing claim lasts from reservation through platform cleanup.
        assert(!next_owner.begin(left.device, &left, bar_ops));
        assert(!a.bus_devs().try_close_all());
        assert(owner.expose(left.device, 0, 0x10000000, 4096, 0, false));
        assert(owner.expose(left.device, 2, 0x20000000, 4096, 0, false));
        const auto first = left.device.bars[0].guest_base;
        const auto second = left.device.bars[2].guest_base;
        assert(!a.bus_devs().unregister_mmio(first, 4096, &left));
        assert(a.bus_devs().mmio(first, 4, false, data) && data == left.read_value);
        assert(a.bus_devs().mmio(second, 4, false, data) && data == left.read_value);
        assert(owner.withdraw(left.device) && owner.withdraw(left.device));
        assert(!a.bus_devs().mmio(first, 4, false, data) && !a.bus_devs().mmio(second, 4, false, data));
        assert(!a.bus_devs().try_close_all() && !next_owner.begin(left.device, &left, bar_ops));
        assert(owner.finish(left.device, false) && a.bus_devs().try_close_all());
        assert(next_owner.begin(left.device, &left, bar_ops));
        assert(next_owner.withdraw(left.device) && next_owner.finish(left.device, true));
        assert(next_owner.reset_if_empty() && b.bus_devs().try_close_all());
        std::puts("VM-owned BAR routes: normal grant/revoke, isolated routes and exclusive ownership through finish PASS");
    }

    void public_memory_boundary() {
        hv host;
        assert(host.init_backend<scripted>({}) == ok);
        hvm a, b;
        pages ap, bp;
        ap.open(host, a);
        bp.open(host, b);
        vm left, right;
        assert(left.bind_memory(a, &left));
        assert(right.bind_memory(b, &right));
        auto &l = *left.memory();
        auto &r = *right.memory();
        assert(l.map_ram(0x2000, {0x202000, 4096, nullptr}, 3, 6));
        assert(r.map_ram(0x2000, {0x302000, 4096, nullptr}, 3, 6));
        assert(l.find(0x2000)->backing.hpa == 0x202000);
        assert(r.find(0x2000)->backing.hpa == 0x302000);
        assert(l.pub() && r.pub());
        assert(l.prot(0x2000, 1) && l.sync());
        assert(l.unmap(0x2000) && !l.find(0x2000) && r.find(0x2000));
        assert(l.try_close() && r.try_close());
        assert(left.unbind_memory() && right.unbind_memory());
        assert(a.close() == ok && b.close() == ok);
        std::puts("HVM memory boundary: positive map/protect/sync/unmap and two-VM isolation PASS");
    }
}  // namespace

int main(int argc, char **argv) {
    if (argc == 2 && std::strcmp(argv[1], "cpu-ownership") == 0) {
        ordinary_serial_pio_completion();
        ordinary_cpu_ownership();
        managed_binding();
        return 0;
    }
    if (argc == 2 && std::strcmp(argv[1], "pci-bars") == 0) {
        guest_bar_binding();
        return 0;
    }
    if (argc == 2 && std::strcmp(argv[1], "memory-boundary") == 0) {
        public_memory_boundary();
        return 0;
    }
    if (argc == 2 && std::strcmp(argv[1], "memory-breakpoints") == 0) {
        memory_breakpoint_apertures();
        return 0;
    }
    assert(argc == 1);
    using namespace syle;
    hv host;
    assert(host.init_backend<scripted>({}) == ok);
    hvm a, b;
    pages ap, bp;
    ap.open(host, a);
    bp.open(host, b);
    vm left, right;
    assert(left.bind_memory(a, &left));
    assert(!right.bind_memory(a, &right) && right.unbind_memory());
    assert(a.close() == hv_status::busy && left.memory());
    assert(right.bind_memory(b, &right));
    assert(left.memory()->map_ram(0x2000, {0x202000, 4096, nullptr}, 3, 6));
    assert(right.memory()->map_ram(0x2000, {0x302000, 4096, nullptr}, 3, 6));
    assert(left.memory()->find(0x2000)->backing.hpa == 0x202000);
    assert(right.memory()->find(0x2000)->backing.hpa == 0x302000);
    assert(left.memory()->pub() && right.memory()->pub());
    assert(a.make_cpu(0) == ok);
    const auto left_root = scripted::last_cpu_root;
    assert(b.make_cpu(0) == ok);
    assert(left_root != 0 && scripted::last_cpu_root != 0 && left_root != scripted::last_cpu_root);
    assert(a.make_cpu(0) == hv_status::busy && a.active_cpus() == 1);
    assert(a.make_cpu(hvm::kMaxCpus) == hv_status::invalid_arg);
    assert(a.close() == hv_status::busy && b.close() == hv_status::busy);
    tickets(a, b);
    auto &c = *a.cpu(0);
    auto &d = *b.cpu(0);
    assert(!left.create_cpu(0, d) && !left.create_cpu(1, c));
    assert(left.create_cpu(0, c) && right.create_cpu(0, d));
    assert(a.destroy_cpu(0) == hv_status::busy && !left.unbind_memory());
    device l{0x45}, r{0x92};
    l.bind(left.dev_bus());
    r.bind(right.dev_bus());
    pio(false, 1);
    hv_exit ex{};
    assert(left.step_cpu(0, 0, ex) == exit_act::cont);
    assert(right.step_cpu(0, 1, ex) == exit_act::cont);
    assert(regs_of(c).rax == 0x3445 && regs_of(d).rax == 0x92);
    assert(l.calls == 1 && r.calls == 1);
    staged_m2_pio(right, d);
    legacy_mmio_and_pio(left, c, l);
    assert(left.destroy_cpu(0) && right.destroy_cpu(0));
    assert(a.destroy_cpu(0) == ok && b.destroy_cpu(0) == ok);
    assert(a.close() == hv_status::busy);
    assert(left.dev_bus().try_close_all() && right.dev_bus().try_close_all());
    assert(left.memory()->try_close() && right.memory()->try_close());
    assert(left.unbind_memory() && right.unbind_memory());
    assert(a.close() == ok && b.close() == ok && host.active_mems() == 0);
    ap.open(host, a);
    ap.detached = false;
    assert(a.close() != ok && host.active_mems() == 1);
    ap.detached = true;
    assert(a.close() == ok && host.active_mems() == 0);
    host.shutdown_backend();
    managed_binding();
    static_aperture();
    std::puts("HVM: owner-only leases, Guest isolation, scalar PIO, unchanged MMIO, stop/retry PASS");
}
