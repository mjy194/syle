// Included only by the opt-in M4 firmware build, inside Host Glue. Keep the
// management VM, its devices, native frames and nested owner completely intact.
namespace probe {
    extern "C" const uint8_t probe_guest_start[], probe_guest_end[];
    constexpr auto ok = hv_status::ok;

    struct guest {
        domain root{};
        vm machine{};
        detail_rt::stage2_pages pool{};
        alignas(16) uint8_t frame[detail_rt::umach_kernel_runtime::kEntryCtxBytes]{};
        mem_grant ram{}, mailbox{};
        uint64_t id{};
        uint16_t expected{}, interrupts{};
        bool running{}, reject_flush{}, refused{};
        unsigned flushed{};
        uint64_t reason{};

        static guest &self(void *p) noexcept { return *static_cast<guest *>(p); }
        static volatile uint8_t *bytes(const mem_grant &g) noexcept {
            return reinterpret_cast<volatile uint8_t *>(krnl::mem::view(g.ext.pages[0]).get());
        }
        bool open(detail_rt::umach_kernel_runtime &rt, uint64_t owner) noexcept {
            id = owner;
            auto &ctrl = rt.manager->controller();
            const stage2_control_ops control{
                this,
                [](void *p) noexcept { return !self(p).running; },
                [](void *p, uint64_t token) noexcept {
                    auto &g = self(p);
                    if (g.reject_flush) { g.refused = true; return false; }
                    if (!detail_rt::krnl_broadcast_invept(nullptr, static_cast<uint16_t>(g.id), token)) return false;
                    ++g.flushed;
                    return true;
                },
                [](void *p) noexcept { return self(p).root.active_vps() == 0; },
                [](void *p) noexcept { return self(p).pool.release(); },
            };
            hv_cpu_controls controls{};
            controls.intercept_hlt = controls.intercept_io = controls.intercept_cpuid = controls.intercept_msr = true;
            if (rt.manager->arch().create_domain(root, controls) != ok ||
                root.init_slat(detail_rt::detect_phys_addr_bits(), pool.tables(), control, ctrl.mem_policy(id)) != ok ||
                !machine.bind_memory(root, this) || !ctrl.alloc_mem(id, 4096, 0, ram) ||
                !ctrl.authorize_mem(id, ram, 0x1000, 7, 6)) return false;
            auto *code = bytes(ram);
            const auto size = reinterpret_cast<uintptr_t>(probe_guest_end) - reinterpret_cast<uintptr_t>(probe_guest_start);
            if (!code || !size || size > 0x800) return false;
            for (size_t i = 0; i < size; ++i) code[i] = probe_guest_start[i];
            expected = static_cast<uint16_t>(id << 12);
            *reinterpret_cast<volatile uint16_t *>(code + 0x800) = expected;
            return true;
        }

        bool start(const mem_grant &peer, const mem_grant &shared) noexcept {
            auto &mem = *machine.memory();
            if (ram.ext.pages[0] == peer.ext.pages[0] || mem.map_ram(0x1000, peer.ext, 7, 6) ||
                !mem.map_ram(0x1000, ram.ext, 7, 6) || !mem.map_ram(0x2000, shared.ext, 3, 6) ||
                !mem.pub() || root.create_vp(0) != ok) return false;
            auto *cpu = root.get_vp(0);
            hv_sregs sr{};
            if (!cpu || !init_reset_frame(*cpu, frame) || cpu->get_sregs(sr) != ok) return false;
            sr.cs.base = sr.cs.selector = 0;
            sr.idt_base = 0x1000;
            hv_gprs regs{};
            regs.rip = 0x1000;
            regs.rflags = 0x202;
            regs.rsp = 0x1ff0;
            regs.rdi = id - 2;
            regs.rbp = 1 - regs.rdi;
            return cpu->set_sregs(sr) == ok && cpu->set_regs(regs) == ok && machine.create_cpu(0, *cpu);
        }

        bool queue_irq() noexcept {
            auto *apic = machine.cpu(0)->apic();
            if (!apic || !apic->inject(static_cast<uint8_t>(0x40 + id - 2), vlapic::mode_fixed_edge)) return false;
            ++interrupts;
            return true;
        }

        bool step(uint32_t core) noexcept {
            if (detail_rt::krnl_current_pcpu(nullptr) != core) return false;
            for (unsigned attempt = 0; attempt < 256; ++attempt) {
                hv_exit ex{};
                running = true;
                const auto act = machine.step_cpu(0, core, ex);
                running = false;
                reason = ex.raw_reason;
                if (act != exit_act::cont) return false;
                if (ex.reason != exit_reason::cpuid) continue;
                hv_gprs regs{};
                ++expected;
                const auto *counters = reinterpret_cast<volatile uint16_t *>(bytes(ram) + 0x800);
                return root.get_vp(0)->get_regs(regs) == ok && regs.rsp == 0x1ff0 && !(regs.rcx & 32u) &&
                       regs.rsi == expected && regs.rdi == id - 2 && regs.rbp == 3 - id &&
                       counters[0] == expected && counters[id - 1] == interrupts && counters[4 - id] == 0;
            }
            return false;
        }

        bool detach() noexcept {
            return machine.destroy_cpu(0) && (!root.get_vp(0) || root.destroy_vp(0) == ok);
        }
        bool close(detail_rt::umach_kernel_runtime &rt) noexcept {
            if (!id) return true;
            reject_flush = false;
            if (!detach()) return false;
            auto *mem = machine.memory();
            if (mem && ((!mem->closed() && !mem->try_close()) || !machine.unbind_memory())) return false;
            if (root.close() != ok || pool.used) return false;
            auto &ctrl = rt.manager->controller();
            if (ram.id && !ctrl.try_free_mem(id, ram)) return false;
            if (mailbox.id && !ctrl.try_free_mem(id, mailbox)) return false;
            return ctrl.reap_mem(id) && !ctrl.has_retained_mem(id);
        }
    };

    struct suite {
        guest a{};
        alignas(guest) std::byte other[sizeof(guest)]{};
        guest *b{};
        unsigned steps{}, switches{}, nested_switches{}, same{}, parallel_pairs{}, retries{};
        bool ready{};

        bool drop_peer(detail_rt::umach_kernel_runtime &rt) noexcept {
            if (!b) return true;
            if (!b->close(rt)) return false;
            b->~guest();
            b = nullptr;
            return true;
        }

        bool parallel(detail_rt::umach_kernel_runtime &rt) noexcept {
            auto &work = rounds[rt.index];
            if (!work.borrow()) return false;
            auto *sync = guest::bytes(a.mailbox);
            const auto ap = krnl::cpu::at(1u);
            const uint64_t tok = ap.next_token();
            const auto sts = ap.disp(
                [](void *p) noexcept { return guest::self(p).step(1); }, b,
                [](void *p) noexcept {
                    auto *s = guest::bytes(*static_cast<const mem_grant *>(p));
                    s[0] = 0;
                    s[1] = 0;
                    s[4] = 1;
                },
                &a.mailbox, tok);
            if (sts != krnl::cpu::call_sts::ok) {
                work.joined();
                return false;
            }
            const bool local = a.step(0);
            bool remote{};
            // On timeout b and its frame remain resident until drain_steps().
            if (ap.join(remote, 20000000u) != krnl::cpu::call_sts::ok) return false;
            work.joined();
            sync[4] = 0;
            return local && remote && sync[0] == 1 && sync[1] == 1;
        }

        bool exercise(detail_rt::umach_kernel_runtime &rt) noexcept {
            auto &ctrl = rt.manager->controller();
            if (detail_rt::krnl_pcpu_count(nullptr) != 2 || !a.open(rt, 2) ||
                !ctrl.alloc_mem(2, 4096, 0, a.mailbox) || !ctrl.authorize_mem(2, a.mailbox, 0x2000, 3, 6)) return false;
            for (unsigned round = 0; round < 8; ++round) {
                b = ::new (other) guest{};
                if (!b->open(rt, 3) || !ctrl.share_mem(2, a.mailbox, 3, 0x2000, 3) ||
                    (!round && !a.start(b->ram, a.mailbox)) || !b->start(a.ram, a.mailbox)) return false;
                for (unsigned i = 0; i < 16; ++i) {
                    if (!a.queue_irq() || !b->queue_irq()) return false;
                    if (round & 1u) {
                        if (!parallel(rt)) return false;
                        ++parallel_pairs;
                    } else {
                        if (!a.step(0) || !b->step(0)) return false;
                        ++same;
                    }
                    a.machine.cpu(0)->apic()->eoi();
                    b->machine.cpu(0)->apic()->eoi();
                }
                if (!b->detach()) return false;
                b->reject_flush = true;
                if (b->machine.memory()->unmap(0x1000) || !b->refused || ctrl.try_free_mem(3, b->ram) ||
                    !a.step(0)) return false;
                const auto before = b->flushed;
                if (!b->close(rt) || b->flushed <= before || !a.step(0)) return false;
                ++retries;
                b->~guest();
                b = nullptr;
            }
            log_text("DOMAIN.PAIR same="); log_hex(same);
            log_text(" parallel="); log_hex(parallel_pairs);
            log_text(" retry="); log_hex(retries);
            log_text(" irq_pairs="); log_hex(a.interrupts);
            ready = true;
            return true;
        }
    };

    alignas(suite) constinit std::byte storage[sizeof(suite)]{};
    constinit suite *live{};

    bool begin(detail_rt::umach_kernel_runtime &rt) noexcept {
        if (rounds[rt.index].pending()) return false;
        if (live) return live->ready;
        live = ::new (storage) suite{};
        if (live->exercise(rt)) return true;
        log_text("DOMAIN.FAIL pair a="); log_hex(live->a.reason);
        log_text(" same="); log_hex(live->same);
        log_text(" parallel="); log_hex(live->parallel_pairs);
        return false;
    }
    bool interleave(detail_rt::umach_kernel_runtime &rt) noexcept {
        if (!live || !live->ready) return false;
        ++live->steps;
        const bool l2 = rt.root->get_vp(0)->nested_l2_active();
        if (!l2 && live->steps % 256u) return true;
        if (!live->a.step(0)) { log_text("DOMAIN.FAIL switch\n"); return false; }
        ++live->switches;
        if (l2) ++live->nested_switches;
        return true;
    }
    bool finish(detail_rt::umach_kernel_runtime &rt) noexcept {
        if (rounds[rt.index].pending()) return false;
        if (!live) return true;
        if (!live->drop_peer(rt) || !live->a.close(rt)) return false;
        log_text("DOMAIN.CLOSED switches="); log_hex(live->switches);
        log_text(" l2_active="); log_hex(live->nested_switches);
        live->~suite();
        live = nullptr;
        return true;
    }
} // namespace probe
