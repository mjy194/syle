#include <cassert>
#include <cstdio>
#include <cstring>

#include "../mach/host_runtime.hpp"
#include "../hv/vmx/hw/vmx_ctx.hpp"
#include "../hv/vmx/nested/nested_vmx.h"
#include "../hv/vmx/nested_test_facade.hpp"
#include "../hv/vmx/vmx_backend.hpp"
#include "../vm/bus_binding.hpp"
#include "../vm/devices/pt_device.hpp"
#include "../vmm.hpp"

namespace {
    using namespace syle;
    constexpr auto ok = hv_status::ok;
    constexpr uint16_t port = 0x3f8;
    constexpr uint64_t bar = 0xfd000000;

    // No ordinary owner API can forge or release the upper VM's leases.
    template <class T>
    concept public_borrow = requires(T &owner, const void *token, domain::slat_view &mmu) {
        owner.borrow_mmu(mmu);
    } || requires(T &owner, const void *token, domain::slat_view &mmu) { owner.borrow_memory_locked(token, nullptr, mmu, false); };
    template <class T>
    concept public_return = requires(T &owner, const void *token) { owner.return_mmu(); } ||
                            requires(T &owner, const void *token) { owner.return_memory_locked(token); };
    template <class T>
    concept public_attach = requires(T &owner, const void *token, vp &cpu) { owner.attach_cpu(0u, cpu); } ||
                            requires(T &owner, const void *token, vp &cpu) { owner.attach_cpu_locked(token, 0u, cpu); };
    template <class T>
    concept public_detach = requires(T &owner, const void *token, vp &cpu) { owner.detach_cpu(0u, cpu); } ||
                            requires(T &owner, const void *token, vp &cpu) { owner.detach_cpu_locked(token, 0u, cpu); };
    static_assert(!public_borrow<domain> && !public_return<domain>);
    static_assert(!public_attach<domain> && !public_detach<domain>);

    // Exercise the actual managed mappings and vp_impl locking / slot
    // lifecycle. Script CPU exits only; no instruction enters a real Guest.
    struct scripted : vmx::backend {
            struct cpu_state {
                    hv_gprs regs{};
                    hv_sregs sregs{};
                    hv_cpu_controls controls{};
            };

            static inline hv_exit next{};
            static inline bool reject_writeback{};
            static inline bool last_nested{};
            static inline uint64_t last_cpu_root{};
            static inline unsigned entries{}, register_writes{}, scalar_commits{};
            static inline void (*on_entry)() noexcept {};
            static inline void *on_controls_context{};
            static inline void (*on_controls)(void *) noexcept {};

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

            static hv_status cpu_destroy(cpu_state &) noexcept {
                return ok;
            }

            static hv_status cpu_bind(cpu_state &, uint32_t) noexcept {
                return ok;
            }

            static hv_status cpu_unbind(cpu_state &) noexcept {
                return ok;
            }

            static hv_status cpu_get_regs(cpu_state &s, hv_gprs &out) noexcept {
                out = s.regs;
                return ok;
            }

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

            static hv_status cpu_get_sregs(cpu_state &s, hv_sregs &out) noexcept {
                out = s.sregs;
                return ok;
            }

            static hv_status cpu_set_sregs(cpu_state &s, const hv_sregs &r) noexcept {
                s.sregs = r;
                return ok;
            }

            static hv_status cpu_get_msr(cpu_state &, uint32_t, uint64_t &) noexcept {
                return hv_status::unsupported;
            }

            static hv_status cpu_set_msr(cpu_state &, uint32_t, uint64_t) noexcept {
                return hv_status::unsupported;
            }

            static hv_status cpu_set_controls(cpu_state &s, const hv_cpu_controls &in) noexcept {
                s.controls = in;
                if (on_controls)
                    on_controls(on_controls_context);
                return ok;
            }

            static hv_status cpu_inject_event(cpu_state &, const hv_event &) noexcept {
                return ok;
            }

            static hv_status cpu_request_irq_window(cpu_state &, bool) noexcept {
                return ok;
            }

            static hv_status cpu_run(cpu_state &s, hv_exit &out) noexcept {
                assert(s.controls.intercept_io);
                last_nested = s.controls.enable_nested;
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
            bool invalidate_ok{true};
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

            void open(hv &host, syle::domain &domain, domain::mapping_policy policy = {}, bool nested = false) noexcept {
                const stage2_table_ops tables{
                    this,
                    [](void *ctx, unsigned, uint64_t) noexcept {
                        auto &p = *static_cast<pages *>(ctx);
                        assert(p.used < 8);
                        std::memset(p.table[p.used], 0, sizeof(p.table[p.used]));
                        return reinterpret_cast<uint64_t>(p.table[p.used++]);
                    },
                    lookup,
                    [](void *ctx, uint64_t pa) noexcept {
                        return lookup(ctx, pa) != nullptr;
                    },
                };
                const stage2_control_ops control{
                    this,
                    [](void *) noexcept {
                        return true;
                    },
                    [](void *ctx, uint64_t) noexcept {
                        return static_cast<pages *>(ctx)->invalidate_ok;
                    },
                    [](void *ctx) noexcept {
                        return static_cast<pages *>(ctx)->detached;
                    },
                    [](void *ctx) noexcept {
                        static_cast<pages *>(ctx)->used = 0;
                        return true;
                    },
                };
                hv_cpu_controls controls{};
                controls.intercept_io = true;
                controls.enable_nested = nested;
                assert(host.create_domain(domain, controls) == ok);
                assert(host.create_domain(domain, {}) == hv_status::busy);
                assert(domain.create_vp(0) == hv_status::invalid_state);
                assert(domain.init_slat(48, tables, control, {}) == hv_status::invalid_arg);
                if (!policy) {
                    // Scripted CPU fixtures use synthetic physical addresses.
                    policy = {this, 1, [](void *, uint64_t owner) noexcept { return owner; },
                              [](void *, uint64_t, uint64_t, uint64_t, uint64_t, uint8_t, uint8_t) noexcept {
                                  return true;
                              }, [](void *, uint64_t) noexcept {}};
                }
                assert(domain.init_slat(48, tables, control, policy) == ok);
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
                    },
                    access,
                    nullptr,
                    nullptr,
                };
                assert(b.register_pio(port, 4, this, &ops));
                assert(b.register_mmio(bar, 8, this, &ops));
            }
    };

    hv_gprs regs_of(vp &cpu) {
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

    void tickets(domain &a, domain &b) {
        auto &first = *a.get_vp(0);
        auto &other = *b.get_vp(0);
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
        assert(a.create_vp(1) == ok);
        assert(a.get_vp(1)->bind_pcpu(2) == ok && a.get_vp(1)->run(y) == ok);
        assert(a.destroy_vp(1) == hv_status::busy);
        const auto old = y.io.id;
        assert(a.get_vp(1)->complete_io(old, {hv_io_outcome::rejected}) == ok);
        assert(a.destroy_vp(1) == ok && a.create_vp(1) == ok);
        assert(a.get_vp(1)->bind_pcpu(2) == ok && a.get_vp(1)->run(y) == ok);
        assert(a.get_vp(1)->complete_io(old, {}) == hv_status::invalid_arg);
        assert(a.get_vp(1)->complete_io(y.io.id, {hv_io_outcome::rejected}) == ok);
        assert(a.destroy_vp(1) == ok);
    }

    void ordinary_serial_pio_completion() {
        struct serial_cpu final : vp {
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
        cpu.exit.qual = (uint64_t{ordinary_port} << 16) | 8u | 1u;  // 16-bit IN.
        hv_exit out{};
        assert(cpu.run_with_io(out) == ok && out.io.kind == hv_io_kind::pio && cpu.io_pending());
        assert(!out.io.write && out.io.width == 2u && out.io.port == ordinary_port);
        assert(cpu.complete_io(out.io.id, {hv_io_outcome::ok, 0x41u}) == ok);
        assert(cpu.regs.rax == ((original_rax & ~UINT64_C(0xffff)) | 0x41u));
        assert(cpu.regs.rip == 0x102u && cpu.commits == 1u && !cpu.io_pending());

        cpu.exit.qual = (uint64_t{ordinary_port} << 16) | 3u;  // 32-bit OUT.
        assert(cpu.run_with_io(out) == ok && out.io.kind == hv_io_kind::pio && cpu.io_pending());
        assert(out.io.write && out.io.width == 4u && out.io.value == cpu.regs.rax);
        const auto prior = cpu.regs.rax;
        assert(cpu.complete_io(out.io.id, {hv_io_outcome::ok, 0u}) == ok);
        assert(cpu.regs.rax == prior && cpu.regs.rip == 0x104u && cpu.commits == 2u && !cpu.io_pending());
        std::puts("HVCPU serial scalar PIO: ordinary IN/OUT share the completion bridge PASS");
    }

    void ordinary_cpu_ownership() {
        hv host;
        syle::domain domain;
        pages pt;
        assert(host.init_backend<scripted>({}) == ok);
        pt.open(host, domain);
        vm upper;
        assert(upper.bind_memory(domain, &upper) && upper.memory()->pub());

        constexpr uint32_t last = syle::domain::kMaxCpus - 1u;
        assert(domain.create_vp(0u) == ok && domain.create_vp(last) == ok);
        auto *first = domain.get_vp(0u);
        auto *edge = domain.get_vp(last);
        assert(first && edge && first != edge && domain.active_vps() == 2u);
        assert(reinterpret_cast<uintptr_t>(first) % 64u == 0 && reinterpret_cast<uintptr_t>(edge) % 64u == 0);
        assert(upper.create_cpu(0u, *first));
        assert(domain.destroy_vp(0u) == hv_status::busy);  // Joined CPU still owned by the VM wrapper.
        assert(edge->bind_pcpu(1u) == ok);
        pio(false, 1u);
        hv_exit ex{};
        assert(edge->run(ex) == ok && ex.io.kind == hv_io_kind::pio && ex.io.width == 1u);
        assert(edge->complete_io(ex.io.id, {hv_io_outcome::ok, 0x41}) == ok);
        assert(regs_of(*edge).rax == 0x41 && regs_of(*edge).rip == 2u);
        assert(domain.destroy_vp(last) == ok && domain.get_vp(last) == nullptr);
        assert(domain.create_vp(last) == ok && domain.active_vps() == 2u);
        assert(regs_of(*domain.get_vp(last)).rip == 0u);
        assert(domain.destroy_vp(last) == ok);
        assert(upper.destroy_cpu(0u) && domain.destroy_vp(0u) == ok && domain.active_vps() == 0u);
        assert(upper.memory()->try_close() && upper.unbind_memory() && domain.close() == ok);
        assert(host.active_mems() == 0u);
        assert(host.shutdown_backend() == syle::hv_status::ok);
        std::puts("HVM fixed CPU membership: final slot, VM pin, scalar PIO, reuse and close PASS");
    }

    void managed_binding() {
        static constexpr guest_backend backend{
            [](void *, uint64_t) {
                return 0;
            },
            [](void *) {
                return 0;
            },
            [](void *) {
                return 0;
            },
            [](void *) {
                return 0;
            },
            nullptr,
            nullptr,
            nullptr,
        };
        const hv_instance_service drain{[](void *) noexcept -> int {
            return 0;
        }};
        const hv_instance_service absent{};
        syle::vmm manager{};
        assert(manager.initialize(1u, &backend, nullptr, nullptr, nullptr));
        assert(manager.init_hv_backend<scripted>({}) == ok);
        domain owner;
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
        assert(!manager.memory() && !manager.owner_domain() && !provider && owner.bound_to(foreign));
        assert(owner.close() == ok);
        assert(foreign.shutdown_backend() == syle::hv_status::ok);
        pt.open(manager.arch(), owner);
        assert(!manager.attach_memory({}, &pt, &absent, hooks, &provider));
        assert(!manager.memory() && !manager.owner_domain() && !provider);
        auto *memory = manager.attach_memory({}, &pt, &drain, hooks, &provider);
        assert(memory && memory->pub() && manager.owner_domain() == &owner && provider == &manager.arch());
        assert(owner.create_vp(0) == ok && manager.create_cpu(0, *owner.get_vp(0)));
        assert(!manager.detach_memory(&owner) && owner.destroy_vp(0) == hv_status::busy);
        assert(manager.destroy_cpu(0) && owner.destroy_vp(0) == ok);
        // The registered drain re-enters REAP even when already disabled.
        // A live root must leave both the manager and unbind tag retryable.
        const auto epoch = manager.arch().backend_epoch();
        for (int attempt = 0; attempt < 2; ++attempt) {
            assert(manager.shutdown() == -SYLE_GUEST_EBUSY);
            assert(manager.memory() == memory && manager.owner_domain() == &owner);
            assert(manager.arch().backend_epoch() == epoch);
        }
        assert(memory->try_close() && manager.detach_memory(&owner) && !manager.owner_domain());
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
        syle::domain domain;
        pages backing;
        vm upper;
        assert(host.init_backend<scripted>({}) == ok);
        backing.open(host, domain);
        assert(upper.bind_memory(domain, &upper));
        auto *mem = upper.memory();
        const mem_region trap{bar, 4096u, region_kind::mmio, 0u, 6u, {backing_kind::trapped}, false};
        assert(mem->add(trap) && mem->pub());
        assert(domain.create_vp(0) == ok);
        auto &member = *domain.get_vp(0);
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
                syle::domain &domain;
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
            assert(c.domain.create_vp(1) == hv_status::busy);
            assert(c.domain.destroy_vp(1) == hv_status::busy);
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
        assert(domain.create_vp(1) == ok && domain.active_vps() == 2u);
        assert(upper.create_cpu(1, *domain.get_vp(1)));
        assert(domain.destroy_vp(1) == hv_status::busy);
        assert(upper.destroy_cpu(1) && domain.destroy_vp(1) == ok && domain.active_vps() == 1u);
        assert(b.unregister_mmio(bar, 4u, &dev));
        assert(b.unregister_mmio(bar + 4u, 4u, &dev));
        assert(b.try_close_all() && dev.closes == 1u);
        assert(upper.destroy_cpu(0) && domain.destroy_vp(0) == ok);
        assert(mem->remove(bar) && mem->try_close() && upper.unbind_memory());
        assert(domain.close() == ok);
        assert(host.shutdown_backend() == syle::hv_status::ok);
        std::puts("Static MMIO aperture: full width, pinned HVM members through publish, ordinary rejoin PASS");
    }

    void staged_m2_pio(vm &guest, vp &cpu) {
        static constexpr uint16_t fixture_port = 0x2f8;
        static constexpr uint64_t old_rip = 0x4000u, old_rax = UINT64_C(0x123456789abcde11);
        static constexpr uint64_t old_rsp = 0x7000u, old_flags = 0x202u;
        static constexpr uint8_t input = 0x73u;

        struct ledger {
                vp &hw;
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
            .pio_stage =
                [](void *p, uint16_t addr, uint8_t width, bool write, uint64_t &value, uint64_t &token) noexcept {
                    auto &s = *static_cast<ledger *>(p);
                    assert(addr == fixture_port && width == 1u && !write && value == old_rax);
                    assert(s.hw.io_pending() && !s.upper_cpu.quiescent());
                    assert(scripted::register_writes == s.baseline_writes &&
                           scripted::scalar_commits == s.baseline_commits);
                    assert(!s.visible && !s.publications);
                    ++s.submissions;
                    if (s.reject)
                        return io_status::rejected;
                    s.staged = input;
                    value = s.staged;
                    token = 1u;
                    return io_status::ok;
                },
            .pio_commit =
                [](void *p, uint64_t token, bool publish) noexcept {
                    auto &s = *static_cast<ledger *>(p);
                    assert(token == 1u && publish && !s.hw.io_pending() && !s.upper_cpu.quiescent());
                    const auto regs = regs_of(s.hw);
                    assert(scripted::register_writes == s.baseline_writes &&
                           scripted::scalar_commits == s.baseline_commits + 1u);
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
        assert(guest.step_cpu(0, 1, exit) == exit_act::fault);  // A normal device decline, not a sticky fault.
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
        domain a, b;
        pages pa, pb;
        vm upper_a, upper_b;
        assert(host.init_backend<scripted>({}) == ok);
        pa.open(host, a);
        pb.open(host, b);
        assert(upper_a.bind_memory_for_breakpoints(a, &upper_a));
        assert(b.create_vp(0) == ok && !upper_b.bind_memory_for_breakpoints(b, &upper_b));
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

        assert(a.create_vp(0) == ok && a.create_vp(1) == ok);
        auto &first = *a.get_vp(0);
        auto &second = *a.get_vp(1);
        auto &unwatched = *b.get_vp(0);
        assert(upper_a.create_cpu(0, first) && upper_a.create_cpu(1, second));
        assert(unwatched.bind_pcpu(2) == ok);
        device untouched{};
        static constexpr dev_ops ops{.mmio = device::access};
        assert(upper_a.dev_bus().register_mmio(watched, 4096u, &untouched, &ops));
        code bytes{{0x8bu, 0x03u}};  // ordinary MOV in the legacy fixture, never decoded on a hit
        upper_a.cpu(0)->bind_guest_mem_sink({&bytes, code::read});
        auto *irq = upper_a.irq().lapic(0);
        assert(irq && irq->wr(vlapic::reg_svr, 0x1ffu) && irq->inject(0x40u, vlapic::mode_fixed_edge));
        assert(upper_a.irq().has_pending(0));

        struct configuration_step {
                vm &guest;
                bool retried{};
        } during_config{upper_a};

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
        static domain *running_domain{};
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
        assert(!upper_a.irq().has_pending(0));  // Retry left delivery to this admitted step.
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
        assert(a.destroy_vp(0) == ok && a.destroy_vp(1) == ok && b.destroy_vp(0) == ok);
        assert(upper_a.dev_bus().try_close_all());
        assert(ma.try_close() && mb.try_close() && upper_a.unbind_memory() && upper_b.unbind_memory());
        assert(a.rm_brkpt(next_id) == hv_status::invalid_state);
        assert(a.close() == ok && b.close() == ok);
        assert(host.shutdown_backend() == syle::hv_status::ok);
        std::puts(
            "HVM memory breakpoints: explicit opt-in, retry keeps IRQ, two vCPUs, typed read/write, no device or RIP "
            "change, release PASS");
    }

    void legacy_mmio_and_pio(vm &guest, vp &cpu, device &local) {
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
        next({{0x88, 0x23}}, true);  // MOV [rbx], AH
        assert(local.data == 0x77 && regs_of(cpu).rip == 2);
        local.data = 0x9a;
        next({{0x8a, 0x23}}, false);  // MOV AH, [rbx]
        assert(regs_of(cpu).rax == 0x1122334455669a88);
        next({{0x4c, 0x0f, 0xbe, 0x03}}, false);  // MOVSX r8, byte [rbx]
        assert(regs_of(cpu).r8 == UINT64_C(0xffffffffffffff9a));
        next({{0x0f, 0xb6, 0x03}}, false);  // MOVZX EAX, byte [rbx]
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
            syle::vmm &manager;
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

            static bool assign(void *ctx, uint64_t, uint16_t, uint8_t slot, uint16_t &irqs) noexcept {
                auto &p = *static_cast<pt_host_fixture *>(ctx);
                assert(!p.hardware_owned && slot == 0);
                static constexpr dev_ops ops{.mmio = read};
                auto &routes = p.manager.guest_bar_routes();
                assert(routes.begin(p.device, &p, ops));
                assert(!routes.begin(p.device, &p, ops));
                assert(routes.can_place(p.device, 0, 4096, false));
                assert(routes.expose(p.device, 0, 0x10000000, 4096, 0, false));
                assert(!routes.expose(p.device, 0, 0x20000000, 4096, 0, false));  // duplicate registration
                assert(!routes.reset_if_empty());
                p.hardware_owned = true;
                ++p.assigns;
                irqs = 1;
                return true;
            }

            static free_rc revoke(void *ctx, uint64_t, uint16_t, uint8_t slot) noexcept {
                auto &p = *static_cast<pt_host_fixture *>(ctx);
                assert(p.hardware_owned && slot == 0);
                const auto addr = p.device.bars[0].guest_base;
                auto &routes = p.manager.guest_bar_routes();
                assert(!routes.finish(p.device, false));  // no release before withdrawal
                assert(routes.withdraw(p.device));
                uint64_t data = 0;
                assert(!p.manager.bus_devs().mmio(addr, 4, false, data));
                assert(!routes.reset_if_empty());  // still holds a platform resource
                p.hardware_owned = false;
                assert(routes.finish(p.device, false));
                ++p.revokes;
                return free_rc::ok;
            }
    };

    void guest_bar_binding() {
        syle::vmm a, b;
        pt_host_fixture left{a, 0x1234}, right{b, 0x5678};
        static constexpr dev_backend_ops ops{pt_host_fixture::assign, pt_host_fixture::revoke};
        assert(a.bind_dev_backend(ops, &left) && b.bind_dev_backend(ops, &right));
        const dev_desc allowed{.bdf = 0x0100, .cls = 0x010800, .flags = dev_desc::kFlagMsi | dev_desc::kFlagDma};
        assert(a.register_pci_inventory(&allowed, 1) && b.register_pci_inventory(&allowed, 1));
        pt_grant l{}, r{}, duplicate{};
        assert(a.assign_dev(1, allowed.bdf, l));
        assert(!a.assign_dev(1, allowed.bdf, duplicate) && left.assigns == 1);
        assert(b.assign_dev(1, allowed.bdf, r) && right.assigns == 1);
        const uint64_t gpa = left.device.bars[0].guest_base;
        assert(gpa != 0 && gpa == right.device.bars[0].guest_base);
        uint64_t data = 0;
        assert(a.bus_devs().mmio(gpa, 4, false, data) && data == left.read_value);
        assert(b.bus_devs().mmio(gpa, 4, false, data) && data == right.read_value);
        assert(a.try_revoke_dev(1, l) && left.revokes == 1 && !left.hardware_owned);
        assert(!a.bus_devs().mmio(gpa, 4, false, data));
        assert(b.bus_devs().mmio(gpa, 4, false, data) && data == right.read_value);
        assert(a.guest_bar_routes().reset_if_empty());
        assert(b.try_revoke_dev(1, r) && right.revokes == 1 && !right.hardware_owned);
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

        // Out-of-order withdrawal/finish of middle devices must release aligned GPA
        // holes without unloading tail devices and allow refilling the full 256 MiB window.
        {
            syle::vmm hole_vm;
            auto &routes = hole_vm.guest_bar_routes();
            constexpr uint64_t k64M = UINT64_C(64) << 20;
            constexpr uint64_t k32M = UINT64_C(32) << 20;
            pt_host_fixture f0{hole_vm, 0x10}, f1{hole_vm, 0x20}, f2{hole_vm, 0x30}, f3{hole_vm, 0x40};
            pt_host_fixture f4{hole_vm, 0x50}, f5{hole_vm, 0x60};
            assert(routes.begin(f0.device, &f0, bar_ops) && routes.expose(f0.device, 0, 0x10000000, k64M, 0, false));
            assert(routes.begin(f1.device, &f1, bar_ops) && routes.expose(f1.device, 0, 0x20000000, k64M, 0, false));
            assert(routes.begin(f2.device, &f2, bar_ops) && routes.expose(f2.device, 0, 0x30000000, k64M, 0, false));
            assert(routes.begin(f3.device, &f3, bar_ops) && routes.expose(f3.device, 0, 0x40000000, k64M, 0, false));
            assert(f0.device.bars[0].guest_base == UINT64_C(0xe0000000));
            assert(f1.device.bars[0].guest_base == UINT64_C(0xe4000000));
            assert(f2.device.bars[0].guest_base == UINT64_C(0xe8000000));
            assert(f3.device.bars[0].guest_base == UINT64_C(0xec000000));
            // Full 256 MiB window is now saturated.
            assert(routes.begin(f4.device, &f4, bar_ops));
            assert(!routes.can_place(f4.device, 0, 4096, false));
            // Withdrawing f1 without finish() must still keep [0xe4000000, 0xe8000000) reserved.
            assert(routes.withdraw(f1.device));
            assert(!routes.can_place(f4.device, 0, k64M, false));
            assert(!routes.can_place(f4.device, 0, 4096, false));
            // Finishing f1 immediately exposes its 64 MiB hole while f2 and f3 remain active at the tail.
            assert(routes.finish(f1.device, false));
            assert(routes.can_place(f4.device, 0, k32M, false));
            assert(routes.expose(f4.device, 0, 0x50000000, k32M, 0, false));
            assert(f4.device.bars[0].guest_base == UINT64_C(0xe4000000));
            assert(routes.begin(f5.device, &f5, bar_ops));
            assert(routes.expose(f5.device, 0, 0x60000000, k32M, 0, false));
            assert(f5.device.bars[0].guest_base == UINT64_C(0xe6000000));
            // Window is saturated again; also test unloading head device f0 out-of-order.
            assert(routes.withdraw(f0.device) && routes.finish(f0.device, false));
            assert(routes.begin(f1.device, &f1, bar_ops));
            assert(routes.expose(f1.device, 0, 0x70000000, k64M, 0, false));
            assert(f1.device.bars[0].guest_base == UINT64_C(0xe0000000));
            // Verify MMIO routing on reused hole and untouched tail device.
            assert(hole_vm.bus_devs().mmio(UINT64_C(0xe4000000), 4, false, data) && data == f4.read_value);
            assert(hole_vm.bus_devs().mmio(UINT64_C(0xe6000000), 4, false, data) && data == f5.read_value);
            assert(hole_vm.bus_devs().mmio(UINT64_C(0xec000000), 4, false, data) && data == f3.read_value);
            assert(hole_vm.bus_devs().mmio(UINT64_C(0xe0000000), 4, false, data) && data == f1.read_value);
            // Tear down all devices and verify empty reset.
            for (auto *fx : {&f1, &f2, &f3, &f4, &f5})
                assert(routes.withdraw(fx->device) && routes.finish(fx->device, false));
            assert(routes.reset_if_empty() && hole_vm.bus_devs().try_close_all());
        }
        std::puts(
            "VM-owned BAR routes: normal grant/revoke, isolated routes, out-of-order hole reuse and exclusive ownership through finish PASS");
    }

    void ordinary_run_turns() {
        hv host;
        assert(host.init_backend<scripted>({}) == ok);
        syle::domain domain;
        pages ram;
        ram.open(host, domain);
        vm guest;
        assert(guest.bind_memory(domain, &guest) && guest.memory()->pub());
        uint64_t clock_samples = 0u;
        assert(guest.bind_c_clock(&clock_samples, [](void *raw, uint64_t *now) {
            *now = ++*static_cast<uint64_t *>(raw);
            return true;
        }));
        assert(domain.create_vp(0) == ok && domain.create_vp(2) == ok);
        auto &bsp = *domain.get_vp(0);
        auto &ap = *domain.get_vp(2);
        assert(guest.create_cpu(0, bsp));
        auto *ap_wrapper = guest.create_cpu(2, ap);
        assert(ap_wrapper && ap_wrapper->init(2, cpu_role::ap));

        // A normal management callback while another slot is being joined
        // has no run admission: clock, IRQ fabric and device work must wait.
        struct enrollment {
                vm &guest;
                uint64_t &ticks;
                bool seen{};
        } enrol{guest, clock_samples};

        scripted::on_controls_context = &enrol;
        scripted::on_controls = [](void *p) noexcept {
            auto &s = *static_cast<enrollment *>(p);
            using namespace mach::detail_rt;
            const auto now = s.ticks;
            const auto entries = scripted::entries;
            assert(s.guest.next_run_cpu().status == hv_status::busy);
            hv_exit not_entered{};
            const auto decision = s.guest.run(0, 0, not_entered);
            assert(decision.source_cpu == 0u && decision.action == exit_act::retry);
            assert(classify_step_completion(true, decision.action) == step_completion::retry_no_commit);
            assert(classify_step_completion(false, decision.action) == step_completion::failure);
            assert(s.ticks == now && scripted::entries == entries && not_entered.reason == exit_reason::none);
            s.seen = true;
        };
        assert(domain.create_vp(1) == ok && enrol.seen);
        scripted::on_controls = nullptr;
        scripted::on_controls_context = nullptr;
        // Ignore hardware-only slot 1 and don't pick an AP still awaiting SIPI.
        auto pick = [&](unsigned expected) {
            const auto out = guest.next_run_cpu();
            assert(out.status == ok && out.cpu == expected);
            return out.cpu;
        };
        assert(pick(0) == 0u && pick(0) == 0u);

        struct turn_ledger {
                vm &guest;
                syle::domain &domain;
                vp &source;
                unsigned staged{}, published{};
                bool stop_on_stage{};
        } d{guest, domain, bsp};

        static constexpr dev_ops ops{
            .pio_stage =
                [](void *p, uint16_t address, uint8_t width, bool wr, uint64_t &value, uint64_t &token) noexcept {
                    auto &l = *static_cast<turn_ledger *>(p);
                    assert(address == port && width == 1u && !wr && l.source.io_pending());
                    assert(l.staged == l.published);
                    ++l.staged;
                    // The supported legacy and new entry points share one bus owner.
                    hv_exit nested_turn{};
                    assert(l.guest.step_cpu(0, 0, nested_turn) == exit_act::retry);
                    // Even a detached slot cannot be changed mid-transfer; the
                    // same membership permit spans hardware and publication.
                    assert(l.domain.destroy_vp(1) == hv_status::busy);
                    if (l.stop_on_stage) {
                        l.guest.request_cpu_stop();
                        assert(!l.guest.cpu_stop_acknowledged());
                    }
                    value = 0x41u;
                    token = l.staged;
                    return io_status::ok;
                },
            .pio_commit =
                [](void *p, uint64_t token, bool publish) noexcept {
                    auto &l = *static_cast<turn_ledger *>(p);
                    assert(publish && token == l.staged && !l.source.io_pending());
                    assert(regs_of(l.source).rip == 2u * token);
                    ++l.published;
                },
        };
        assert(guest.dev_bus().register_pio(port, 1u, &d, &ops));
        pio(false, 1u);
        const auto entries = scripted::entries;
        const auto commits = scripted::scalar_commits;
        hv_exit exit{};
        const auto first = guest.run(0, 0, exit);
        assert(first.source_cpu == 0u && first.action == exit_act::cont);
        assert(d.staged == 1u && d.published == 1u && scripted::entries == entries + 1u &&
               scripted::scalar_commits == commits + 1u);
        assert(guest.step_cpu(0, 0, exit) == exit_act::cont);
        assert(d.staged == 2u && d.published == 2u && scripted::entries == entries + 2u &&
               scripted::scalar_commits == commits + 2u);
        assert(regs_of(bsp).rax == 0x41u && regs_of(ap).rip == 0u);

        // An ordinary guest ICR write takes the actual VM exit route; it
        // must not write another pCPU's architectural registers on the sender.
        auto send = [&](hv_ipi_mode mode, uint8_t vector) {
            auto regs = regs_of(bsp);
            regs.rcx = 0x830u;
            regs.rdx = 2u;
            regs.rax = (static_cast<uint64_t>(mode) << 8) | vector;
            assert(bsp.set_regs(regs) == ok);
            scripted::next = {};
            scripted::next.reason = exit_reason::msr_write;
            scripted::next.insn_len = 2u;
            const auto result = guest.run(0, 0, exit);
            assert(result.source_cpu == 0u && result.action == exit_act::cont);
        };
        send(hv_ipi_mode::fixed, 0x55u);
        assert(guest.irq().has_pending(2u) && ap_wrapper->waiting_sipi());
        const auto waiting_entries = scripted::entries;
        const auto waiting = guest.run(2, 2, exit);
        assert(waiting.source_cpu == 2u && waiting.action == exit_act::halt);
        assert(guest.irq().has_pending(2u) && scripted::entries == waiting_entries);

        auto apr = regs_of(ap);
        apr.rip = 0x222u;
        assert(ap.set_regs(apr) == ok);
        send(hv_ipi_mode::init, 0u);
        send(hv_ipi_mode::startup, 0x10u);
        assert(ap_wrapper->waiting_sipi() && regs_of(ap).rip == 0x222u && ap.bound_pcpu() < 0);
        const auto selected = pick(2u);
        scripted::next = {};
        const auto running_entries = scripted::entries;
        const auto second = guest.run(selected, 2, exit);
        assert(second.source_cpu == selected && second.action == exit_act::cont &&
               scripted::entries == running_entries + 1u);
        hv_sregs startup{};
        assert(ap.get_sregs(startup) == ok && ap.bound_pcpu() == 2 && ap.pcpu_pinned());
        assert(startup.cs.base == 0x10000u && startup.cs.selector == 0x1000u && startup.cs.limit == 0xffffu &&
               startup.cs.attr == 0x009bu && regs_of(ap).rip == 0u && regs_of(ap).rflags == UINT64_C(0x2));
        assert(startup.ds.base == 0u && startup.ds.limit == 0xffffu && startup.ds.attr == 0x0093u &&
               startup.es.base == 0u && startup.es.limit == 0xffffu && startup.es.attr == 0x0093u &&
               startup.fs.base == 0u && startup.fs.limit == 0xffffu && startup.fs.attr == 0x0093u &&
               startup.gs.base == 0u && startup.gs.limit == 0xffffu && startup.gs.attr == 0x0093u &&
               startup.ss.base == 0u && startup.ss.limit == 0xffffu && startup.ss.attr == 0x0093u &&
               startup.tr.selector == 0u && startup.tr.base == 0u && startup.tr.limit == 0xffffu &&
               startup.tr.attr == 0x008bu && startup.ldtr.attr == 0x10000u && startup.gdt_limit == 0xffffu &&
               startup.idt_limit == 0xffffu && startup.cr0 == UINT64_C(0x60000010) && startup.cr4 == 0u &&
               startup.dr7 == UINT64_C(0x400));
        assert(!ap_wrapper->waiting_sipi() && !guest.irq().has_pending(2u));
        assert(pick(0u) == 0u);
        d.stop_on_stage = true;
        auto last = regs_of(bsp);
        last.rip = 2u * d.published;
        assert(bsp.set_regs(last) == ok);
        pio(false, 1u);
        assert(guest.run(0, 0, exit).action == exit_act::cont);
        assert(guest.cpu(0)->stopped() && guest.cpu_stop_acknowledged() && d.published == 3u);
        const auto stopped_at = clock_samples;
        assert(guest.next_run_cpu().status == hv_status::busy && guest.run(0, 0, exit).action == exit_act::retry);
        assert(d.published == 3u && clock_samples == stopped_at);
        assert(guest.dev_bus().unregister_pio(port, 1u, &d));
        assert(guest.destroy_cpu(0) && guest.destroy_cpu(2));
        assert(domain.destroy_vp(0) == ok && domain.destroy_vp(1) == ok && domain.destroy_vp(2) == ok);
        assert(guest.memory()->try_close() && guest.unbind_memory() && domain.close() == ok);
        assert(host.shutdown_backend() == syle::hv_status::ok);
        std::puts(
            "HVM run: membership admission before clocks/IRQ, firmware no-commit deferral, directed IPI, exact-once "
            "PIO and drained stop PASS");
    }

    void ordinary_step_abi() {
        syle::vmm manager{};

        struct counters {
                syle::vmm &manager;
                unsigned turns{}, stops{};
        } c{manager};

        static constexpr guest_backend backend{
            [](void *, uint64_t) {
                return 0;
            },
            [](void *raw) {
                auto &p = *static_cast<counters *>(raw);
                using namespace mach::detail_rt;
                const auto choice = p.manager.next_run_cpu();
                if (choice.status == hv_status::busy)
                    return 0;
                if (choice.status != ok || choice.cpu != 0u)
                    return 1;
                hv_exit hardware{};
                const auto result = p.manager.run_cpu(choice.cpu, 0, hardware);
                if (result.source_cpu != choice.cpu)
                    return 1;
                const auto status = classify_step_completion(true, result.action);
                if (status == step_completion::retry_no_commit)
                    return 0;
                if (status != step_completion::publish)
                    return 1;
                ++p.turns;
                return 0;
            },
            [](void *raw) {
                auto &p = *static_cast<counters *>(raw);
                p.manager.request_cpu_stop();
                if (!p.manager.cpu_stop_acknowledged())
                    return 1;
                ++p.stops;
                return 0;
            },
            [](void *) {
                return 0;
            },
            nullptr,
            nullptr,
            nullptr,
        };
        const hv_instance_service drain{[](void *) noexcept -> int {
            return 0;
        }};
        assert(manager.initialize(1u, &backend, &c, nullptr, nullptr));
        assert(manager.init_hv_backend<scripted>({}) == ok && manager.enable() == 0);
        const auto handle = manager.call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
        assert(handle > 0);
        syle::domain domain;
        pages ram;
        ram.open(manager.arch(), domain);
        memory_binding_hooks hooks{};
        hooks.tag = &domain;
        hooks.context = &ram;
        hooks.domain = &domain;
        const void *provider{};
        auto *m = manager.attach_memory({}, &ram, &drain, hooks, &provider);
        assert(m && m->pub());
        assert(domain.create_vp(0) == ok && manager.create_cpu(0, *domain.get_vp(0)));

        device port_device{0x41u};
        port_device.bind(manager.bus_devs());
        const auto entries = scripted::entries;
        const auto commits = scripted::scalar_commits;
        pio(false, 1u);
        for (unsigned pass = 0; pass < 2; ++pass) {
            assert(manager.call(1u, SYLE_GUEST_START, handle, 0u) == 0);
            assert(manager.call(1u, SYLE_GUEST_STEP, handle, 0u) == 0);
            assert(manager.call(1u, SYLE_GUEST_STOP, handle, 0u) == 0);
        }
        assert(c.turns == 4u && c.stops == 2u && port_device.calls == 4u && scripted::entries == entries + 4u &&
               scripted::scalar_commits == commits + 4u);
        assert(regs_of(*domain.get_vp(0)).rip == 8u);
        assert(manager.destroy_cpu(0) && domain.destroy_vp(0) == ok);
        assert(m->try_close() && manager.detach_memory(&domain) && domain.close() == ok);
        assert(manager.call(1u, SYLE_GUEST_DESTROY, handle, 0u) == 0 && manager.shutdown() == 0);
        std::puts(
            "Guest ABI: production VMM START -> STEP -> STOP -> START uses one typed run/device retirement per turn "
            "PASS");
    }

    void ordinary_vmx_reflection() {
        using vmx_backend = vmx::backend;
        constexpr uint32_t pcpu = 4u;
        constexpr uint64_t vmcs01 = 0x12000u, vmcs02 = 0x14000u, vmcs12 = 0x18000u;
        constexpr uint64_t l2_rip = 0x2000u, l2_rsp = 0x3000u;
        constexpr uint64_t l1_rip = 0x5000u, l1_rsp = 0x6000u, l1_cr3 = 0x7000u;

        struct fake_transport {
                uint64_t selected{vmcs01}, target_rip{}, target_rsp{}, target_cr3{};
                uint32_t entries{}, writes{}, switches{};
        } hw;

        vmx_session session{};
        session.cpu.active = true;
        session.ops.context = &hw;
        session.ops.vmwrite = [](void *ctx, uint32_t field, uint64_t v) {
            auto &s = *static_cast<fake_transport *>(ctx);
            assert(s.selected == vmcs01);
            ++s.writes;
            switch (field) {
                case 0x681eu:
                    s.target_rip = v;
                    break;
                case 0x681cu:
                    s.target_rsp = v;
                    break;
                case 0x6802u:
                    s.target_cr3 = v;
                    break;
                default:
                    break;
            }
            return true;
        };
        const vmx_backend::pcpu_transport transport{
            .session = &session,
            .run_ctx = &hw,
            .vmread =
                [](void *ctx, uint32_t field, uint64_t *out) noexcept {
                    assert(static_cast<fake_transport *>(ctx)->selected == vmcs02);
                    switch (field) {
                        case 0x4402u:
                            *out = 10u;
                            break;  // Ordinary CPUID exit.
                        case 0x440cu:
                            *out = 2u;
                            break;
                        case 0x681eu:
                            *out = l2_rip;
                            break;
                        case 0x681cu:
                            *out = l2_rsp;
                            break;
                        case 0x6820u:
                            *out = 0x202u;
                            break;
                        default:
                            *out = 0;
                            break;
                    }
                    return true;
                },
            .enter =
                [](void *ctx) noexcept {
                    auto &s = *static_cast<fake_transport *>(ctx);
                    assert(s.selected == vmcs02);
                    ++s.entries;
                    return true;
                },
            .current_vmcs =
                [](void *ctx) noexcept {
                    return static_cast<fake_transport *>(ctx)->selected;
                },
            .switch_vmcs =
                [](void *ctx, uint64_t from, uint64_t to) noexcept {
                    auto &s = *static_cast<fake_transport *>(ctx);
                    assert(s.selected == from);
                    s.selected = to;
                    ++s.switches;
                    return true;
                },
        };
        assert(vmx_backend::register_pcpu(pcpu, transport) == ok);
        detail::vp_impl<vmx_backend> hv0{}, hv1{};
        assert(hv0.init_backend(0u, 0x201eu, {}) == ok);
        assert(hv1.init_backend(1u, 0x201eu, {}) == ok);
        auto &cpu = hv0.state();
        auto l1 = vmx_backend::attach_nested(hv0);
        auto other_l1 = vmx_backend::attach_nested(hv1);
        assert(l1 && other_l1 && l1 != other_l1);
        using nested_test = vmx::nested_test_facade;
        using op = vmx_backend::nested_op;
        using status = vmx_backend::nested_exec_status;
        auto exec_vmcs = [](vmx_backend::nested_handle owner, op instruction, uint64_t operand = 0u,
                            uint64_t field = 0u, uint64_t value = 0u) {
            uint64_t ignored{}, flags{};
            return nested_test::execute(owner, instruction, operand, field, value, 0x2u, ignored, flags);
        };
        constexpr uint64_t l1_vmxon = 0x1a000u;
        for (auto owner : {l1, other_l1}) {
            assert(nested_test::init(owner, l1_vmxon, vmcs12, 48u));
            assert(exec_vmcs(owner, op::vmxon, l1_vmxon) == status::success);
            assert(exec_vmcs(owner, op::vmclear, vmcs12) == status::success);
            assert(exec_vmcs(owner, op::vmptrld, vmcs12) == status::success);
        }
        assert(exec_vmcs(other_l1, op::vmwrite, 0u, 0x681eu, 0x1100u) == status::success);
        assert(exec_vmcs(l1, op::vmwrite, 0u, 0x6c14u, l1_rsp) == status::success);
        assert(exec_vmcs(l1, op::vmwrite, 0u, 0x6c16u, l1_rip) == status::success);
        assert(exec_vmcs(l1, op::vmwrite, 0u, 0x6c02u, l1_cr3) == status::success);
        assert(exec_vmcs(l1, op::vmlaunch) == status::entry_request);
        nested_test::bind_synthetic_vmcs(cpu, static_cast<int32_t>(pcpu), vmcs01, 0x201eu, 0x80000011u);
        uint32_t resume = 1u;
        cpu.bind_native_resume(&resume);
        uint64_t native_gpr[16]{0x31u};
        cpu.bind_native_gprs(native_gpr);

        assert(vmx_backend::cpu_nested_enter_l2(cpu, vmcs12, vmcs02, false, 0) == ok);
        assert(resume == 0u && vmx_backend::cpu_nested_l2_active(cpu));
        hv_exit ex{};
        assert(vmx_backend::cpu_run(cpu, ex) == ok && ex.reason == exit_reason::cpuid && hw.entries == 1u);
        assert(nested_test::entry_commit(l1));
        assert(vmx_backend::cpu_finish_nested_l2(cpu, ex, l1.sink_context(), nested_test::peek_cb,
                                                 nested_test::exit_store_cb, nested_test::current_gpa_cb,
                                                 nested_test::return_from_l2_cb) == ok);

        uint64_t value = 0;
        assert(!nested_test::running(l1));
        assert(nested_test::peek(l1, 0x4402u, value) && value == 10u);
        assert(nested_test::peek(l1, 0x440cu, value) && value == 2u);
        assert(nested_test::peek(l1, 0x681eu, value) && value == l2_rip);
        assert(nested_test::peek(l1, 0x681cu, value) && value == l2_rsp);
        assert(nested_test::peek(other_l1, 0x681eu, value) && value == 0x1100u);
        assert(!vmx_backend::cpu_nested_l2_active(cpu) && nested_test::gprs(cpu).rip == l1_rip &&
               nested_test::gprs(cpu).rsp == l1_rsp && nested_test::gprs(cpu).rax == 0x31u && resume == 1u);
        assert(hw.selected == vmcs01 && hw.switches == 2u && hw.entries == 1u && hw.target_rip == l1_rip &&
               hw.target_rsp == l1_rsp && hw.target_cr3 == l1_cr3);

        // The transport, VMCS HPA constants and native save area above
        // are test-owned; no VMXON or control page was allocated by the vCPU.
        nested_test::unbind_synthetic_vmcs(cpu);
        assert(cpu.destroy() == ok && hv1.state().destroy() == ok);
        detail::vp_impl<vmx_backend> reused{};
        assert(reused.init_backend(2u, 0x201eu, {}) == ok);
        auto next_l1 = vmx_backend::attach_nested(reused);
        assert(next_l1 && !nested_test::has_root(next_l1));
        assert(reused.state().destroy() == ok);

        session.cpu.active = false;
        assert(vmx_backend::unregister_pcpu(pcpu) == ok);
        std::puts(
            "VMX owners: independent VMCS12 at identical GPA, normal CPUID reflection, L1 restore and slot reuse PASS");
    }

#if defined(SYLE_NESTED_VMX_TIMER)
    uint64_t vmx_test_tsc{};

    void ordinary_vmx_nested_turns() {
        using vmx_backend = vmx::backend;
        using op = vmx_backend::nested_op;
        using status = vmx_backend::nested_exec_status;
        constexpr uint32_t pcpu_id = 5u;
        constexpr uint64_t vmxon = 0x10000u, vmcs01 = 0x11000u, vmcs02 = 0x12000u;
        constexpr uint64_t vmcs12 = 0x18000u, virtual_vmxon = 0x19000u;
        constexpr uint64_t l1_rip = 0x4000u, l1_rsp = 0x5000u, l1_cr3 = 0x6000u;
        constexpr uint64_t l2_rip = 0x7000u, l2_rsp = 0x8000u;
        constexpr uint64_t l2_timer_count = 20u;
        constexpr uint64_t l1_ram = 0x20000u, read_gpa = 0x6000u;
        constexpr uint64_t ept02_pages = 0x100000u;
        constexpr unsigned ept02_single_leaf_pages = 2u * 4u + 1u;  // Four table/metadata pairs and leaf metadata.

        struct vmcs_values {
                uint64_t rip{}, rsp{}, flags{}, cr3{}, primary{}, secondary{}, timer{};
                uint64_t efer{}, entry{}, tr_limit{}, tr_ar{};
        };

        struct fixture {
                alignas(4096) uint32_t pages[2][1024]{};
                alignas(4096) uint64_t l1_ram_pages[5][512]{};
                alignas(4096) uint64_t l0_tables[8][512]{};
                alignas(4096) uint64_t l2_tables[ept02_single_leaf_pages][512]{};
                vmcs_values outer{}, inner{};
                uint64_t current{};
                unsigned enters{}, allocations{}, clears_l2{}, freed{}, l0_count{}, l2_count{}, l2_freed{};
                unsigned outer_reason{10u}, inner_reason{48u};
                unsigned first_l2_turn{UINT32_MAX};
                uint32_t resume{};
                uint64_t gprs[16]{};

                vmcs_values &active() noexcept {
                    return current == vmcs01 ? outer : inner;
                }
        } f;

        vmx_session session{};
        session.cpu.active = true;
        session.cpu.page = vmxon;
        session.basic = 7u;  // Known trusted revision from a synthetic active transport.
        session.caps.physical_bits = 48u;
        session.ops.context = &f;
        session.ops.read_msr = [](void *, uint32_t msr, uint64_t *value) {
            *value = (msr == 0x487u || msr == 0x489u) ? UINT64_MAX : 0u;
            return true;
        };
        session.ops.invept = [](void *, uint64_t eptp) { return eptp == (ept02_pages | 0x1eu); };
        session.ops.vmclear = [](void *ctx, uint64_t pa) {
            auto &m = *static_cast<fixture *>(ctx);
            if (m.current == pa)
                m.current = 0u;
            if (pa == vmcs02)
                ++m.clears_l2;
            return true;
        };
        session.ops.vmptrld = [](void *ctx, uint64_t pa) {
            static_cast<fixture *>(ctx)->current = pa;
            return true;
        };
        session.ops.vmwrite = [](void *ctx, uint32_t field, uint64_t val) {
            auto &m = *static_cast<fixture *>(ctx);
            assert(m.current == vmcs01 || m.current == vmcs02);
            auto &v = m.active();
            switch (field) {
                case 0x681eu:
                    v.rip = val;
                    break;
                case 0x681cu:
                    v.rsp = val;
                    break;
                case 0x6820u:
                    v.flags = val;
                    break;
                case 0x6802u:
                    v.cr3 = val;
                    break;
                case 0x4002u:
                    v.primary = val;
                    break;
                case 0x401eu:
                    v.secondary = val;
                    break;
                case 0x482eu:
                    v.timer = val;
                    break;
                case 0x2806u:
                    v.efer = val;
                    break;
                case 0x4012u:
                    v.entry = val;
                    break;
                case 0x480eu:
                    v.tr_limit = val;
                    break;
                case 0x4822u:
                    v.tr_ar = val;
                    break;
                default:
                    break;
            }
            return true;
        };
        const vmx_backend::pcpu_transport transport{
            .session = &session,
            .run_ctx = &f,
            .vmread =
                [](void *ctx, uint32_t field, uint64_t *out) noexcept {
                    auto &m = *static_cast<fixture *>(ctx);
                    assert(m.current == vmcs01 || m.current == vmcs02);
                    const auto &v = m.active();
                    switch (field) {
                        case 0x4402u:
                            *out = m.current == vmcs01 ? m.outer_reason : m.inner_reason;
                            break;
                        case 0x440cu:
                            *out = m.current == vmcs01 ? (m.outer_reason == 20u ? 3u : 2u) : 0u;
                            break;
                        case 0x6400u:
                            *out = m.current == vmcs02 && m.inner_reason == 48u ? 3u : 0u;
                            break;
                        case 0x2400u:
                            *out = m.current == vmcs02 && m.inner_reason == 48u ? read_gpa : 0u;
                            break;
                        case 0x681eu:
                            *out = v.rip;
                            break;
                        case 0x681cu:
                            *out = v.rsp;
                            break;
                        case 0x6820u:
                            *out = v.flags;
                            break;
                        case 0x6802u:
                            *out = v.cr3;
                            break;
                        case 0x4002u:
                            *out = v.primary;
                            break;
                        case 0x401eu:
                            *out = v.secondary;
                            break;
                        case 0x2806u:
                            *out = v.efer;
                            break;
                        case 0x6800u:
                            *out = 0x80000011u;
                            break;
                        default:
                            *out = 0u;
                            break;
                    }
                    return true;
                },
            .enter =
                [](void *ctx) noexcept {
                    auto &m = *static_cast<fixture *>(ctx);
                    assert(m.current == (m.enters < m.first_l2_turn ? vmcs01 : vmcs02));
                    ++m.enters;
                    m.resume = 1u;
                    return true;
                },
            .current_vmcs =
                [](void *ctx) noexcept {
                    return static_cast<fixture *>(ctx)->current;
                },
            .switch_vmcs =
                [](void *ctx, uint64_t from, uint64_t to) noexcept {
                    auto &m = *static_cast<fixture *>(ctx);
                    assert(m.current == from);
                    m.current = to;
                    return true;
                },
        };
        assert(vmx_backend::register_pcpu(pcpu_id, transport) == ok);
        // A real tracked EPT01 maps four ordinary VMX table pages and one
        // data page, so the L2 read hits the actual EPT02 refill path.
        auto table_lookup = [](void *ctx, uint64_t hpa) noexcept -> uint64_t * {
            auto &m = *static_cast<fixture *>(ctx);
            for (auto &page : m.l1_ram_pages)
                if (reinterpret_cast<uint64_t>(page) == hpa)
                    return page;
            for (unsigned i = 0; i < m.l0_count; ++i)
                if (reinterpret_cast<uint64_t>(m.l0_tables[i]) == hpa)
                    return m.l0_tables[i];
            return nullptr;
        };
        const stage2_table_ops tables{
            &f,
            [](void *ctx, unsigned, uint64_t) noexcept {
                auto &m = *static_cast<fixture *>(ctx);
                assert(m.l0_count < 8u);
                return reinterpret_cast<uint64_t>(m.l0_tables[m.l0_count++]);
            },
            table_lookup,
            [](void *ctx, uint64_t hpa) noexcept {
                auto &m = *static_cast<fixture *>(ctx);
                for (unsigned i = 0; i < m.l0_count; ++i)
                    if (reinterpret_cast<uint64_t>(m.l0_tables[i]) == hpa)
                        return true;
                return false;
            },
        };
        const stage2_control_ops controls{
            &f,
            [](void *) noexcept {
                return true;
            },
            [](void *, uint64_t) noexcept {
                return true;
            },
            [](void *) noexcept {
                return true;
            },
            [](void *ctx) noexcept {
                static_cast<fixture *>(ctx)->l0_count = 0u;
                return true;
            },
        };
        uint32_t ept01_slot{};
        uint64_t ept01_root{}, ept01{};
        assert(vmx_backend::mmu_managed_acquire(ept01_slot) == ok);
        assert(vmx_backend::mmu_managed_init(ept01_slot, 48u, tables, controls, ept01_root, ept01) == ok);
        hv_mmu view{};
        assert(vmx_backend::mmu_managed_borrow(ept01_slot, view) == ok);
        for (unsigned i = 0; i < 5u; ++i)
            assert(view.map(l1_ram + i * 4096u, reinterpret_cast<uint64_t>(f.l1_ram_pages[i]), 4096u, 7u, 6u) ==
                   hv_mmu_rc::ok);
        for (unsigned i = 0; i < 3u; ++i)
            f.l1_ram_pages[i][0] = (l1_ram + (i + 1u) * 4096u) | 7u;
        // A guest paging-structure update can fault with R+W. Preserve IPAT
        // and ignore L1 software metadata when constructing the hardware leaf.
        f.l1_ram_pages[3][read_gpa >> 12u] = (l1_ram + 4u * 4096u) | 0x77u | (UINT64_C(1) << 52);
        assert(view.pub() && vmx_backend::mmu_managed_accepts_vcpu(ept01_slot));

        host_ops services{};
        services.smp.current_pcpu = [](void *) noexcept { return pcpu_id; };
        services.pages.ctx = &f;
        services.pages.alloc_page = [](void *ctx, uint64_t &pa, void *&va) noexcept {
            auto &m = *static_cast<fixture *>(ctx);
            if (m.current == 0u && m.enters == 0u) {
                pa = vmcs01;
                va = m.pages[0];
            } else {
                assert(m.l2_count < ept02_single_leaf_pages);
                pa = ept02_pages + m.l2_count * 4096u;
                va = m.l2_tables[m.l2_count++];
            }
            return true;
        };
        services.pages.try_free_page = [](void *ctx, uint64_t pa, void *va) noexcept {
            auto &m = *static_cast<fixture *>(ctx);
            if (pa != vmcs01) {
                const auto index = (pa - ept02_pages) / 4096u;
                assert(index < m.l2_count && va == m.l2_tables[index]);
                ++m.l2_freed;
                return true;
            }
            assert(pa == vmcs01 && va == m.pages[0] && m.current != vmcs01);
            ++m.freed;
            return true;
        };

        detail::vp_impl<vmx_backend> live_cpu{};
        assert(live_cpu.init_backend(0, ept01, services) == ok);
        live_cpu.on_native_bound(nullptr, f.gprs, &f.resume);
        assert(live_cpu.bind_pcpu(pcpu_id) == ok && f.current == vmcs01);
        vm guest;
        auto *wrapper = guest.create_cpu(0u, live_cpu);
        assert(wrapper);
        hv_exit ex{};
        auto cpuid_vmx = [&]() {
            auto regs = regs_of(live_cpu);
            regs.rax = 1u;
            assert(live_cpu.set_regs(regs) == ok);
            assert(guest.step_cpu(0u, pcpu_id, ex) == exit_act::cont && ex.reason == exit_reason::cpuid);
            return (regs_of(live_cpu).rcx & (1u << 5)) != 0u;
        };
        assert(!cpuid_vmx());  // An unconfigured hardware vCPU must not advertise VMX.
        const vmx::backend::nested_plat platform{&f,
                                                 [](void *ctx, uint64_t &pa, void *&va) noexcept {
                                                     auto &m = *static_cast<fixture *>(ctx);
                                                     ++m.allocations;
                                                     pa = vmcs02;
                                                     va = m.pages[1];
                                                     return true;
                                                 },
                                                 []() noexcept {
                                                     return vmx_test_tsc;
                                                 },
                                                 []() noexcept {
                                                     return 48u;
                                                 },
                                                 nullptr,
                                                 [](void *, uint64_t, void *, size_t, bool) noexcept {
                                                     return false;
                                                 },  // Register-only fixture.
                                                 [](void *, uint64_t, uint64_t, uint64_t, uint64_t &) noexcept {
                                                     return false;
                                                 },
                                                 true,
                                                 true};
        using nested_test = vmx::nested_test_facade;
        auto l1 = vmx_backend::attach_nested(live_cpu, &platform);
        assert(l1 && nested_test::init(l1, virtual_vmxon, vmcs12, 48u));
        wrapper->bind_nested_sink({l1.sink_context(), nullptr, vmx_backend::read_nested_msr});
        assert(cpuid_vmx() && f.enters == 2u);  // Exact production attachment shape.
        f.outer_reason = 31u;                   // Ordinary Guest RDMSR through the real VM STEP.
        auto read_msr = [&](uint32_t msr) {
            auto regs = regs_of(live_cpu);
            regs.rcx = msr;
            const uint64_t rip = regs.rip;
            assert(live_cpu.set_regs(regs) == ok);
            assert(guest.step_cpu(0u, pcpu_id, ex) == exit_act::cont && ex.reason == exit_reason::msr_read);
            regs = regs_of(live_cpu);
            assert(regs.rip == rip + 2u);
            return (regs.rdx << 32u) | (regs.rax & UINT64_C(0xffffffff));
        };
        const vmx_nested_caps_config legacy_caps{true, false, false, true, vmx_backend::kDefaultNestedTimerShift, 0u};
        uint64_t legacy_pin{};
        assert(vmx_nested_capability_msr(0x48du, &legacy_caps, &legacy_pin));
        assert((legacy_pin & (UINT64_C(1) << 38u)) != 0u && read_msr(0x48du) == legacy_pin);
        assert(read_msr(0x3au) == UINT64_C(0x5));
        assert(read_msr(0x485u) == SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT);
        const unsigned before_l2 = f.enters;
        f.first_l2_turn = before_l2 + 1u;
        f.outer_reason = 20u;
        const auto logical = [&](op cmd, uint64_t operand, uint64_t field = 0u, uint64_t value = 0u) {
            uint64_t result{}, flags{};
            return nested_test::execute(l1, cmd, operand, field, value, 2, result, flags);
        };
        assert(logical(op::vmxon, virtual_vmxon) == status::success);
        assert(logical(op::vmclear, vmcs12) == status::success);
        assert(logical(op::vmptrld, vmcs12) == status::success);
        assert(logical(op::vmwrite, 0, 0x4000u, 1u << 6) == status::success);
        assert(logical(op::vmwrite, 0, 0x4002u, 1u << 31) == status::success);
        // L1 requests 64-bit guest and host mode without either EFER load.
        // The zero-filled EFER fields must not clear LME/LMA on either leg.
        assert(logical(op::vmwrite, 0, 0x4012u, 1u << 9) == status::success);
        assert(logical(op::vmwrite, 0, 0x400cu, 1u << 9) == status::success);
        assert(logical(op::vmwrite, 0, 0x0c0cu, 0x40u) == status::success);
        assert(logical(op::vmwrite, 0, 0x401eu, 1u << 1) == status::success);
        assert(logical(op::vmwrite, 0, 0x201au, l1_ram | 0x1eu) == status::success);
        assert(logical(op::vmwrite, 0, 0x482eu, l2_timer_count) == status::success);
        assert(logical(op::vmwrite, 0, 0x681eu, l2_rip) == status::success);
        assert(logical(op::vmwrite, 0, 0x681cu, l2_rsp) == status::success);
        assert(logical(op::vmwrite, 0, 0x6c16u, l1_rip) == status::success);
        assert(logical(op::vmwrite, 0, 0x6c14u, l1_rsp) == status::success);
        assert(logical(op::vmwrite, 0, 0x6c02u, l1_cr3) == status::success);

        vmx_test_tsc = 1000u;
        assert(guest.step_cpu(0u, pcpu_id, ex) == exit_act::cont && ex.reason == exit_reason::none &&
               f.enters == before_l2 + 1u);
        assert(live_cpu.nested_l2_active() && !nested_test::running(l1));
        assert(f.pages[1][0] == 7u && f.allocations == 1u && f.inner.timer != 0u);
        assert(f.inner.rip == l2_rip && f.inner.rsp == l2_rsp && f.resume == 0u);
        assert((f.inner.efer & 0x500u) == 0x500u && (f.inner.entry & (1u << 9)));

        // The first successful L2 entry needs only a local EPT02 fill.
        // It is invisible to L1 but commits the virtual launch before return.
        vmx_test_tsc = 1050u;
        assert(guest.step_cpu(0u, pcpu_id, ex) == exit_act::cont && ex.reason == exit_reason::none &&
               ex.guest_phys == read_gpa && f.enters == before_l2 + 2u);
        assert(f.l2_count == ept02_single_leaf_pages && live_cpu.nested_l2_active() && nested_test::running(l1));
        assert(f.l2_tables[6][read_gpa >> 12u] == (reinterpret_cast<uint64_t>(f.l1_ram_pages[4]) | 0x77u));
        assert(!view.can_edit() && view.prot(l1_ram + 4 * 4096u, 4096u, 1) != hv_mmu_rc::ok);
        uint64_t saved_reason = UINT64_MAX;
        assert(nested_test::peek(l1, 0x4402u, saved_reason) && saved_reason == 0u);

        // Early timer reschedules within the original timer deadline; the
        // launched state stays stable and no extra native entry is issued.
        f.inner_reason = 52u;
        vmx_test_tsc = 1100u;
        assert(guest.step_cpu(0u, pcpu_id, ex) == exit_act::cont && ex.reason == exit_reason::none &&
               f.enters == before_l2 + 3u);
        assert(live_cpu.nested_l2_active() && nested_test::running(l1) && f.resume == 1u);
        assert(nested_test::peek(l1, 0x4402u, saved_reason) && saved_reason == 0u);

        // Expiry reflects exactly one timer exit and restores L1, no new
        // hardware entry within run(). Dispatch never needs raw VMX reasons.
        vmx_test_tsc = 1400u;
        assert(guest.step_cpu(0u, pcpu_id, ex) == exit_act::cont && ex.reason == exit_reason::none &&
               f.enters == before_l2 + 4u);
        assert(!live_cpu.nested_l2_active() && !nested_test::running(l1));
        assert(nested_test::peek(l1, 0x4402u, saved_reason) && saved_reason == 52u);
        assert(f.current == vmcs01 && f.outer.rip == l1_rip && f.outer.rsp == l1_rsp && f.outer.cr3 == l1_cr3);
        assert((f.outer.efer & 0x500u) == 0x500u && (f.outer.entry & (1u << 9)));
        assert(f.outer.tr_limit == 0x67u && f.outer.tr_ar == 0x8bu);
        assert(!view.can_edit()); // Reflection alone leaves the derived leaf alive.
        assert(f.allocations == 1u && live_cpu.clear_nested_l2_vmcs(vmcs02) == ok && f.clears_l2 == 2u);
        assert(view.can_edit());
        assert(guest.destroy_cpu(0u));
        assert(live_cpu.pin_pcpu(false) == ok);
        assert(live_cpu.unbind_pcpu() == ok && live_cpu.state().destroy() == ok && f.freed == 1u);
        assert(f.l2_freed == f.l2_count);
        vmx_backend::mmu_managed_revoke(ept01_slot);
        assert(vmx_backend::mmu_managed_close(ept01_slot) == ok);
        assert(vmx_backend::mmu_managed_release(ept01_slot) == ok && f.l0_count == 0u);
        session.cpu = {};
        assert(vmx_backend::unregister_pcpu(pcpu_id) == ok);
        std::puts(
            "VMX live VM turn: CPUID/RDMSR capability, VMLAUNCH -> local RAM fill -> early timer -> deadline "
            "reflection PASS");
    }
#endif

    void public_memory_boundary() {
        hv host;
        assert(host.init_backend<scripted>({}) == ok);
        struct pool {
            uint64_t next{0x202000};
            uint64_t scatter[2]{0x410000, 0x880000};
            unsigned failures{};
        } backing;
        ::vmm::quota grants;
        assert(grants.bind_backend({
            [](void *ctx, uint64_t vm_id, uint64_t size, uint32_t, hv_phys_ext &ext) noexcept {
                assert(vm_id != 0u);
                auto &p = *static_cast<pool *>(ctx);
                if (size == 8192) ext = {0, size, p.scatter};
                else {
                    ext = {p.next, size, nullptr};
                    p.next += 0x100000;
                }
                return true;
            },
            [](void *ctx, uint64_t vm_id, const hv_phys_ext &) noexcept {
                assert(vm_id != 0u);
                auto &p = *static_cast<pool *>(ctx);
                if (!p.failures) return free_rc::ok;
                --p.failures;
                return free_rc::retry;
            }}, &backing));
        domain a, b;
        pages ap, bp;
        ap.open(host, a, grants.policy(1));
        bp.open(host, b, grants.policy(2), true);
        mem_grant first{}, second{}, scattered{};
        assert(grants.alloc(1, 4096, 0, first) && grants.alloc(2, 4096, 0, second));
        assert(grants.alloc(1, 8192, 0, scattered));
        const auto stale = first;
        auto forged = first;
        forged.ext.hpa = second.ext.hpa;
        assert(!grants.try_free(1, forged));
        assert(!grants.authorize(1, forged, 0x2000, 3, 6));
        assert(!grants.authorize(1, first, UINT64_MAX - 4095, 3, 6));
        assert(!grants.authorize(2, first, 0x2000, 3, 6));
        assert(grants.authorize(1, first, 0x2000, 3, 6));
        assert(grants.authorize(2, second, 0x2000, 3, 6));
        assert(!grants.authorize(1, scattered, 0x1000, 5, 6));
        assert(grants.authorize(1, scattered, 0x4000, 5, 6));
        assert(!grants.share(1, first, 2, 0x2000, 1));
        assert(!grants.share(1, first, 2, 0x4000, 7));
        assert(grants.share(1, first, 2, 0x4000, 1));
        vm left, right;
        assert(left.bind_memory(a, &left));
        assert(right.bind_memory(b, &right));
        auto &l = *left.memory();
        auto &r = *right.memory();
        assert(!l.map_ram(0x2000, second.ext, 3, 6));
        assert(!l.map_ram(0x3000, first.ext, 3, 6));
        assert(!l.map_ram(0x2000, {first.ext.hpa, 8192, nullptr}, 3, 6));
        assert(!l.map_ram(0x2000, first.ext, 7, 6));
        assert(!l.map_ram(0x2000, first.ext, 3, 0));
        assert(l.map_ram(0x2000, first.ext, 3, 6));
        assert(!l.map_ram(0x4000, {backing.scatter[0], 8192, nullptr}, 5, 6));
        assert(l.map_ram(0x4000, scattered.ext, 5, 6));
        assert(r.map_ram(0x2000, second.ext, 3, 6));
        assert(!r.map_ram(0x4000, first.ext, 3, 6));
        assert(r.map_ram(0x4000, first.ext, 1, 6));
        assert(l.find(0x2000)->backing.hpa == 0x202000);
        assert(r.find(0x2000)->backing.hpa == 0x302000);
        assert(l.pub() && r.pub());
        assert(a.create_vp(0) == ok && b.create_vp(0) == ok);
        assert(left.create_cpu(0, *a.get_vp(0)) && right.create_cpu(0, *b.get_vp(0)));
        device ld{0x45}, rd{0x92};
        ld.bind(left.dev_bus());
        rd.bind(right.dev_bus());
        pio(false, 1);
        hv_exit ex{};
        assert(left.step_cpu(0, 0, ex) == exit_act::cont && right.step_cpu(0, 1, ex) == exit_act::cont);
        assert(ld.calls == 1 && rd.calls == 1);
        assert(left.destroy_cpu(0) && a.destroy_vp(0) == ok && left.dev_bus().try_close_all());
        assert(!r.prot(0x4000, 3) && !r.retype(0x4000, 0) && !r.failed());
        assert(!l.prot(0x4000, 7) && !l.failed());
        assert(l.prot(0x2000, 1) && l.sync());
        ap.invalidate_ok = false;
        assert(!l.unmap(0x2000) && !grants.try_free(1, first));
        assert(!l.try_close() && !grants.try_free(1, scattered));
        ap.invalidate_ok = true;
        assert(l.try_close() && left.unbind_memory() && a.close() == ok);
        assert(grants.try_free(1, scattered) && !grants.try_free(1, first));
        pio(false, 1);
        assert(right.step_cpu(0, 1, ex) == exit_act::cont && rd.calls == 2);
        assert(right.destroy_cpu(0) && b.destroy_vp(0) == ok && right.dev_bus().try_close_all());
        assert(r.find(0x2000) && r.find(0x4000) && r.prot(0x2000, 1) && r.sync());
        assert(r.try_close() && right.unbind_memory() && b.close() == ok);
        assert(grants.try_free(2, second) && grants.try_free(1, first));
        ap.open(host, a, grants.policy(1));
        assert(left.bind_memory(a, &left));
        assert(!left.memory()->map_ram(0x2000, stale.ext, 3, 6));
        assert(grants.alloc(1, 8192, 0, scattered));
        assert(grants.authorize(1, scattered, 0x4000, 5, 6));
        uint64_t wrong_pages[]{backing.scatter[0], stale.ext.hpa};
        assert(!left.memory()->map_ram(0x4000, {0, 8192, wrong_pages}, 5, 6));
        assert(left.memory()->failed() && !left.memory()->pub() && !grants.try_free(1, scattered));
        assert(left.memory()->try_close() && left.unbind_memory() && a.close() == ok);
        assert(grants.try_free(1, scattered));
        for (unsigned round = 0; round < 3; ++round) {
            ap.open(host, a, grants.policy(1));
            assert(!grants.authorize(1, stale, 0x2000, 3, 6));
            mem_grant all[::vmm::quota::kMaxGrants]{};
            for (unsigned i = 0; i < ::vmm::quota::kMaxGrants; ++i) {
                assert(grants.alloc(1, 4096, 0, all[i]));
                assert(grants.authorize(1, all[i], i * 4096, 3, 6));
            }
            ap.detached = false;
            assert(a.close() != ok && !grants.try_free(1, all[17]));
            ap.detached = true;
            assert(a.close() == ok);
            backing.failures = 3;
            for (unsigned i = 0; i < ::vmm::quota::kMaxGrants; ++i)
                assert(grants.try_free(1, all[(i * 17) % ::vmm::quota::kMaxGrants]) == (i >= 3));
            assert(grants.stats().pending == 3 && grants.reap(1) && !grants.has_retained());
        }
        assert(host.shutdown_backend() == ok);
        std::puts("SLAT: grant checks, shared pins, invalidation retry and full-capacity recovery PASS");
    }

    // Exactly two physical pages. A recycled allocation must reuse the same
    // HPA while its neighbour stays live, even after a failed free and reap.
    struct stress_pool {
        static constexpr uint64_t base = 0x200000;
        bool used[2]{};
        uint64_t blocked{};

        static bool alloc(void *ctx, uint64_t vm_id, uint64_t bytes, uint32_t, hv_phys_ext &out) noexcept {
            assert(vm_id != 0u);
            auto &pool = *static_cast<stress_pool *>(ctx);
            assert(bytes == 4096);
            for (unsigned i = 0; i < 2; ++i) {
                if (pool.used[i]) continue;
                pool.used[i] = true;
                out = {base + i * 4096, bytes, nullptr};
                return true;
            }
            return false;
        }

        static free_rc release(void *ctx, uint64_t vm_id, const hv_phys_ext &ext) noexcept {
            assert(vm_id != 0u);
            auto &pool = *static_cast<stress_pool *>(ctx);
            const auto i = (ext.hpa - base) / 4096;
            assert(i < 2 && pool.used[i] && ext.hpa == base + i * 4096);
            if (ext.hpa == pool.blocked) return free_rc::retry;
            pool.used[i] = false;
            return free_rc::ok;
        }
    };

    struct stress_guest {
        static constexpr uint64_t gpa = 0x2000;
        domain owner;
        pages tables;
        vm guest;
        device uart{};
        mem_grant grant{}, previous{};
        uint64_t id{}, root{}, tag{};
        hv_io_id ticket{};

        void start(hv &host, ::vmm::quota &memory, stress_guest &peer, uint64_t identity, unsigned generation) {
            id = identity;
            tables.open(host, owner, memory.policy(id), id == 2);
            assert(guest.bind_memory(owner, &guest));
            auto &view = *guest.memory();
            assert(memory.alloc(id, 4096, 0, grant));
            if (previous.id) {
                assert(grant.id != previous.id && grant.ext.hpa == previous.ext.hpa);
                assert(!memory.authorize(id, previous, gpa, 3, 6) && !memory.try_free(id, previous));
                assert(!view.map_ram(gpa, previous.ext, 3, 6));
            }
            assert(memory.authorize(id, grant, gpa, 3, 6));
            if (peer.grant.id) assert(!view.map_ram(gpa, peer.grant.ext, 3, 6));
            assert(view.map_ram(gpa, grant.ext, 3, 6) && view.pub());
            assert(owner.create_vp(0) == ok);
            if (peer.grant.id) assert(!guest.create_cpu(0, *peer.owner.get_vp(0)));
            root = scripted::last_cpu_root;
            assert(root && root != peer.root);
            auto &cpu = *owner.get_vp(0);
            assert(cpu.bind_pcpu(0) == ok);
            hv_exit ex{};
            assert(cpu.run(ex) == ok && cpu.io_pending());
            if (previous.id) assert(cpu.complete_io(ticket, {}) == hv_status::invalid_arg);
            if (peer.grant.id) assert(cpu.complete_io(peer.ticket, {}) == hv_status::invalid_arg);
            assert(cpu.io_pending() && owner.destroy_vp(0) == hv_status::busy);
            ticket = ex.io.id;
            assert(cpu.complete_io(ticket, {hv_io_outcome::rejected}) == ok);
            tag = (uint64_t{generation} << 16) | (id << 8);
            hv_gprs regs{};
            regs.rax = tag;
            regs.rip = 0x1000;
            assert(cpu.set_regs(regs) == ok && guest.create_cpu(0, cpu));
            uart = {id == 1 ? 0x45u : 0x92u};
            uart.bind(guest.dev_bus());
        }

        void step() {
            hv_exit ex{};
            const auto before = uart.calls;
            assert(guest.step_cpu(0, 0, ex) == exit_act::cont);
            assert(scripted::last_nested == (id == 2) && uart.calls == before + 1);
            const auto regs = regs_of(*owner.get_vp(0));
            assert(regs.rax == (tag | uart.data) && regs.rip == 0x1000 + 2 * uart.calls);
            const auto *region = guest.memory()->find(gpa);
            assert(region && region->backing.hpa == grant.ext.hpa && guest.memory()->ready());
        }

        void stop(hv &host, ::vmm::quota &memory, stress_pool &pool, stress_guest *peer) {
            assert(owner.destroy_vp(0) == hv_status::busy && owner.close() == hv_status::busy);
            assert(guest.destroy_cpu(0) && owner.destroy_vp(0) == ok && guest.dev_bus().try_close_all());
            auto &view = *guest.memory();
            if (peer) {
                tables.invalidate_ok = false;
                assert(!view.unmap(gpa) && !view.try_close() && !memory.try_free(id, grant));
                assert(tables.used && host.active_mems() == 2 && host.shutdown_backend() == hv_status::busy);
                peer->step();
                tables.invalidate_ok = true;
                tables.detached = false;
                assert(!view.try_close() && !memory.try_free(id, grant));
                peer->step();
                tables.detached = true;
            }
            assert(view.try_close() && guest.unbind_memory());
            assert(!memory.try_free(id, grant) && owner.close() == ok && !tables.used);
            previous = grant;
            if (peer) {
                assert(host.active_mems() == 1);
                peer->step();
                pool.blocked = grant.ext.hpa;
                assert(!memory.try_free(id, grant) && !grant.id && !memory.reap(id));
                assert(memory.stats(id).pending == 1 && !memory.has_retained(peer->id));
                mem_grant extra{};
                assert(!memory.alloc(id, 4096, 0, extra));
                peer->step();
                pool.blocked = 0;
                assert(memory.reap(id) && !memory.has_retained());
            } else {
                assert(memory.try_free(id, grant));
            }
        }
    };

    void domain_stress() {
        hv host;
        assert(host.init_backend<scripted>({}) == ok);
        stress_pool pool;
        ::vmm::quota memory;
        assert(memory.bind_backend({stress_pool::alloc, stress_pool::release}, &pool));
        stress_guest pair[2];
        const unsigned before = scripted::entries;
        pio(false, 1);
        pair[0].start(host, memory, pair[1], 1, 0);
        pair[1].start(host, memory, pair[0], 2, 0);
        constexpr unsigned cycles = 256, turns = 64;
        for (unsigned cycle = 0; cycle < cycles; ++cycle) {
            auto &victim = pair[cycle % 2];
            auto &survivor = pair[1 - cycle % 2];
            assert(pool.used[0] && pool.used[1] && host.active_mems() == 2);
            assert(!memory.try_free(survivor.id, victim.grant));
            for (unsigned i = 0; i < turns; ++i) pair[(cycle + i) % 2].step();
            victim.stop(host, memory, pool, &survivor);
            victim.start(host, memory, survivor, victim.id, cycle + 1);
        }
        pair[0].step();
        pair[1].step();
        pair[1].stop(host, memory, pool, nullptr);
        pair[0].stop(host, memory, pool, nullptr);
        assert(!pool.used[0] && !pool.used[1] && !memory.has_retained() && !host.active_mems());
        assert(host.shutdown_backend() == ok);
        // Each start also issues one direct VP run to probe stale completion tickets.
        const unsigned steps = scripted::entries - before - (cycles + 2);
        assert(steps == cycles * (turns + 4) + 2);
        std::printf("Domain stress: %u rolling replacements, %u scripted VM steps, ordinary + Nested PASS\n",
                    cycles, steps);
    }
}  // namespace

int main(int argc, char **argv) {
#if defined(SYLE_NESTED_VMX_TIMER)
    if (argc == 2 && std::strcmp(argv[1], "vmx-native-turns") == 0) {
        ordinary_vmx_nested_turns();
        return 0;
    }
#endif
    if (argc == 2 && std::strcmp(argv[1], "vmx-reflection-normal") == 0) {
        ordinary_vmx_reflection();
        return 0;
    }
    if (argc == 2 && std::strcmp(argv[1], "run-turns") == 0) {
        ordinary_run_turns();
        ordinary_step_abi();
        static_aperture();
        return 0;
    }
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
    if (argc == 2 && std::strcmp(argv[1], "domain-stress") == 0) {
        domain_stress();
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
    domain a, b;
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
    assert(a.create_vp(0) == ok);
    const auto left_root = scripted::last_cpu_root;
    assert(b.create_vp(0) == ok);
    assert(left_root != 0 && scripted::last_cpu_root != 0 && left_root != scripted::last_cpu_root);
    assert(a.create_vp(0) == hv_status::busy && a.active_vps() == 1);
    assert(a.create_vp(syle::domain::kMaxCpus) == hv_status::invalid_arg);
    assert(a.close() == hv_status::busy && b.close() == hv_status::busy);
    tickets(a, b);
    auto &c = *a.get_vp(0);
    auto &d = *b.get_vp(0);
    assert(!left.create_cpu(0, d) && !left.create_cpu(1, c));
    assert(left.create_cpu(0, c) && right.create_cpu(0, d));
    assert(a.destroy_vp(0) == hv_status::busy && !left.unbind_memory());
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
    assert(a.destroy_vp(0) == ok && b.destroy_vp(0) == ok);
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
    assert(host.shutdown_backend() == syle::hv_status::ok);
    managed_binding();
    static_aperture();
    std::puts("HVM: owner-only leases, Guest isolation, scalar PIO, unchanged MMIO, stop/retry PASS");
}
