#include "../mach/umach.hpp"
#include <cassert>

namespace {
    using namespace syle::mach;

    struct slot {
        umach machine{};
        bool held{}, fail_setup{}, fail_stop{}, fail_flush{}, fail_release{};
        unsigned stops{}, flushes{}, releases{};
        umach::bridge callbacks{
            this,
            [](void *ctx) noexcept {
                auto &s = *static_cast<slot *>(ctx);
                ++s.stops;
                return !s.fail_stop;
            },
            [](void *ctx) noexcept {
                auto &s = *static_cast<slot *>(ctx);
                ++s.flushes;
                return !s.fail_flush;
            },
            [](void *ctx) noexcept {
                auto &s = *static_cast<slot *>(ctx);
                ++s.releases;
                assert(!s.machine.quiesce() && !s.machine.flush() && !s.machine.reap());
                if (s.fail_release) return false;
                s.held = false;
                return true;
            },
            [](void *ctx, uint64_t, uint32_t, acpi) noexcept {
                auto &s = *static_cast<slot *>(ctx);
                assert(!s.held);
                s.held = true;
                return !s.fail_setup;
            },
        };

        bool create() {
            assert(machine.bind_bridge(&callbacks) && machine.conf({.ram_sz = 4096}));
            return machine.setup();
        }

        void isolated() {
            assert(machine.faulted() && !machine.ready());
            assert(!machine.quiesce() && !machine.flush());
            assert(!machine.bind_bridge(nullptr) && !machine.conf({}) && !machine.setup());
        }
    };
}

int main() {
    slot a, b, c;
    auto &m = a.machine;
    for (unsigned i = 0; i < 2; ++i)
        assert(m.quiesce() && m.flush() && m.reap() && !m.ready() && !m.faulted());
    assert(m.bind_bridge(&a.callbacks) && !m.conf({.vcpus = 0}));
    assert(m.quiesce() && m.flush() && !a.stops && !a.flushes);
    a.fail_release = true;
    assert(!m.reap());
    a.isolated();
    a.fail_release = false;
    assert(m.reap() && a.releases == 2);

    a.fail_setup = true;
    assert(!a.create() && a.held);
    a.isolated();
    assert(b.create() && c.create());
    b.fail_stop = c.fail_flush = true;
    assert(!b.machine.quiesce() && c.machine.quiesce() && !c.machine.flush());
    b.isolated();
    c.isolated();
    assert(b.stops == 1 && !b.flushes && c.stops == 1 && c.flushes == 1);
    a.fail_release = true;
    assert(!m.reap() && a.held && m.cur_conf().ram_sz == 4096);
    a.isolated();
    assert(b.machine.reap() && !b.held && a.held && c.held);
    b.fail_stop = false;
    assert(b.create());
    assert(c.machine.reap() && !c.held && a.held && b.held);
    c.fail_flush = a.fail_setup = a.fail_release = false;
    assert(m.reap() && !a.held && !m.cur_conf().ram_sz);
    assert(c.create() && a.create());
    slot *slots[]{&b, &a, &c};
    for (auto *s : slots) {
        assert(s->held && s->machine.ready());
        assert(s->machine.quiesce() && s->machine.flush() && s->machine.reap());
        assert(!s->held && s->machine.quiesce() && s->machine.flush() && s->machine.reap());
    }
    assert(a.releases == 5 && b.releases == 2 && c.releases == 2);
}
