#pragma once

#include "../../hvpp/hv/entry_observer.hpp"
#include "../../include/hv/hv_types.hpp"
#include "../../include/syle/host_log.h"

namespace syle::mach::detail_rt::perf {
    // Keep the hot path in TSC ticks. Each interval starts and ends on one pCPU.
    inline uint64_t stamp() noexcept {
        uint32_t lo, hi;
        __asm__ volatile("lfence; rdtsc; lfence" : "=a"(lo), "=d"(hi) :: "memory");
        return (uint64_t{hi} << 32) | lo;
    }

    struct cost {
        uint64_t count{}, ticks{}, peak{};
        void add(uint64_t dt) noexcept {
            ++count;
            ticks += dt;
            if (dt > peak) peak = dt;
        }
    };

    struct timer {
        cost &target;
        uint64_t start{stamp()};
        ~timer() noexcept {
            const auto end = stamp();
            if (end >= start) target.add(end - start);
        }
    };

    // Broadcast requests can originate outside the coordinated device path.
    struct shared_timer {
        cost *target;
        uint64_t start{stamp()};
        ~shared_timer() noexcept {
            const auto end = stamp();
            if (!target || end < start) return;
            const auto dt = end - start;
            __atomic_fetch_add(&target->count, 1u, __ATOMIC_RELAXED);
            __atomic_fetch_add(&target->ticks, dt, __ATOMIC_RELAXED);
            auto old = __atomic_load_n(&target->peak, __ATOMIC_RELAXED);
            while (old < dt && !__atomic_compare_exchange_n(&target->peak, &old, dt, false,
                                                            __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
        }
    };

    struct sample {
        uint64_t start{}, before{}, after{}, relock{};
        uint32_t code{};
        bool confirmed{};
    };

    // One writer per vCPU until the coordinator has confirmed every join.
    struct alignas(64) cpu {
        static constexpr unsigned overflow = 80;
        sample current{};
        uint64_t steps{}, skipped{}, invalid{}, prepare{}, guest{}, post{}, relock{}, skipped_ticks{};
        cost acquire{}, lapic{}, ioapic{}, hpet{}, exits[overflow + 1]{};

        void begin(uint64_t now) noexcept { current = {.start = now}; }
        void mark(entry_phase phase, uint32_t code, uint64_t now) noexcept {
            switch (phase) {
                case entry_phase::before: current.before = now; break;
                case entry_phase::after: current.after = now; break;
                case entry_phase::confirmed_exit:
                    current.confirmed = true;
                    current.code = code;
                    break;
            }
        }
        void finish(uint64_t end, const hv_exit &exit) noexcept {
            const auto &s = current;
            ++steps;
            if (end < s.start) { ++invalid; return; }
            // Retry, parked, entry failure or unreadable exit. Never invent a VM exit.
            if (!s.confirmed) {
                ++skipped;
                skipped_ticks += end - s.start;
                return;
            }
            if (s.before < s.start || s.after < s.before || end < s.after || s.relock > end - s.after) {
                ++invalid;
                return;
            }
            const auto handler = end - s.after - s.relock;
            prepare += s.before - s.start;
            guest += s.after - s.before;
            post += handler;
            relock += s.relock;
            exits[s.code < overflow ? s.code : overflow].add(handler);
            // Subsets of EPT exits. Do not infer an address from an absent field.
            if (s.code == 48 && (exit.valid_fields & kHvExitValidGuestPhys)) {
                switch (exit.guest_phys & ~UINT64_C(4095)) {
                    case 0xfee00000: lapic.add(handler); break;
                    case 0xfec00000: ioapic.add(handler); break;
                    case 0xfed00000: hpet.add(handler); break;
                }
            }
        }
    };

    struct host {
        cost dispatch{}, join{}, remote{}, poll{}, notify{}, display{}, read{}, write{}, flush{}, memory{}, shootdown{};
    };

    inline void number(const char *prefix, uint64_t value) noexcept {
        char buf[21]{};
        auto *p = buf + 20;
        do { *--p = static_cast<char>('0' + value % 10); value /= 10; } while (value);
        log_text(prefix);
        log_text(p);
    }
    inline void metric(const char *name, const cost &c) noexcept {
        number(name, c.count);
        number(",", c.ticks);
        number(",", c.peak);
    }

    template<unsigned Limit> struct window {
        uint64_t start_ns{}, end_ns{};
        host services{};
        cpu cpus[Limit]{};

        void reset(unsigned n) noexcept {
            start_ns = end_ns = 0;
            services = {};
            for (unsigned i = 0; i < n; ++i) cpus[i] = {};
        }
        // A power-off may finish on an AP. Keep that boundary until the BSP
        // has joined the entire wave, including the other VMs' workers.
        void close_at(uint64_t now, bool force) noexcept {
            if (!end_ns && start_ns && now > start_ns && (force || now - start_ns >= UINT64_C(5000000000)))
                end_ns = now;
        }
        void publish(unsigned slot, uint64_t generation, unsigned n, uint64_t khz) noexcept {
            if (!end_ns || !khz || !n || n > Limit) return;
            const auto t0 = stamp();
            number("PERF.WINDOW vm=", slot);
            number(" gen=", generation);
            number(" start_ns=", start_ns);
            number(" wall_ns=", end_ns - start_ns);
            number(" khz=", khz);
            number(" cpus=", n);
            log_text("\n");
            const auto &h = services;
            metric("PERF.HOST dispatch=", h.dispatch);
            metric(" join=", h.join);
            metric(" remote=", h.remote);
            metric(" poll=", h.poll);
            metric(" notify=", h.notify);
            metric(" display=", h.display);
            metric(" read=", h.read);
            metric(" write=", h.write);
            metric(" flush=", h.flush);
            metric(" memory=", h.memory);
            metric(" shootdown=", h.shootdown);
            log_text("\n");
            for (unsigned i = 0; i < n; ++i) {
                const auto &c = cpus[i];
                number("PERF.CPU id=", i);
                number(" steps=", c.steps);
                number(" skipped=", c.skipped);
                number(" invalid=", c.invalid);
                number(" skipped_ticks=", c.skipped_ticks);
                number(" prepare=", c.prepare);
                number(" guest=", c.guest);
                number(" post=", c.post);
                number(" relock=", c.relock);
                metric(" acquire=", c.acquire);
                if (c.lapic.count) metric(" lapic=", c.lapic);
                if (c.ioapic.count) metric(" ioapic=", c.ioapic);
                if (c.hpet.count) metric(" hpet=", c.hpet);
                for (unsigned j = 0; j <= cpu::overflow; ++j) {
                    if (!c.exits[j].count) continue;
                    number(" x", j);
                    metric("=", c.exits[j]);
                }
                log_text("\n");
            }
            number("PERF.END start_ns=", start_ns);
            number(" log_ticks=", stamp() - t0);
            log_text("\n");
            reset(n);
        }
    };

    // BSP only. Check every nested round before touching even the first
    // window. One common cutoff excludes serial output for preceding slots.
    template<class Machines, class Rounds>
    bool publish_wave(Machines &machines, Rounds &rounds, unsigned mask, uint64_t now, uint64_t khz) noexcept {
        for (auto *rt : machines) {
            if (rt && (mask & (1u << rt->index)) && (rt->running || rounds[rt->index].pending())) return false;
        }
        for (auto *rt : machines) {
            if (!rt || !(mask & (1u << rt->index))) continue;
            rt->timings().close_at(now, false);
            rt->timings().publish(rt->index, rt->generation, rt->vcpu_count, khz);
        }
        return true;
    }
}
