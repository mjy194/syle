#include "../hv_host_lifetime.hpp"
#include "../../hvpp/support/aperture_gate.hpp"

#include <cassert>
#include <initializer_list>

using namespace syle::mach::detail_rt;

namespace {
    struct owner {
        syle::detail::aperture_gate run, membership;
        unsigned releases{};
    };

    struct round_model {
        owner &vm;
        syle::detail::aperture_borrow run;
        syle::detail::aperture_edit membership;
        unsigned mask;
        round_model(owner &o, unsigned m) : vm(o), run(o.run), membership(&o.membership), mask(m) {
            assert(run && membership);
        }
        ~round_model() { ++vm.releases; }
    };

    constinit resident_round<round_model> rounds{};

    const round_model *launch(owner &o) {
        return rounds.begin(o, 7);
    }

    void late_completion() {
        owner o{};
        auto *ap = launch(o);
        unsigned pending = 6;
        auto retired = [&] { return pending == 0; };
        for (unsigned bit : {4u, 2u}) {
            assert(!rounds.drain(retired));
            assert(o.run.borrowed() && !syle::detail::aperture_borrow(o.membership));
            assert(!rounds.begin(o, 7) && !o.releases);
            assert(ap->mask & bit);
            pending &= ~bit;
        }
        assert(rounds.drain(retired) && rounds.drain(retired));
        assert(!o.run.borrowed() && syle::detail::aperture_borrow(o.membership));
        assert(o.releases == 1 && rounds.begin(o, 7));
        rounds.joined();
        assert(o.releases == 2);
    }

    struct ops {
        bool ready[4]{false, true, false, false};
        bool drained{}, fail_open{true}, fail_close{true};
        unsigned closes{};
        bool online(unsigned) { return true; }
        bool active(unsigned id) { return ready[id]; }
        bool open(unsigned id) {
            assert(!ready[id]);
            if (id == 3 && fail_open)
                return false;
            ready[id] = true;
            return true;
        }
        bool drain() { return drained; }
        bool close(unsigned id) {
            assert(drained);
            if (!ready[id])
                return true;
            closes = closes * 10 + id;
            if (id == 2 && fail_close)
                return false;
            ready[id] = false;
            return true;
        }
    };

    void rollback(bool boot_bsp) {
        session_ownership<4> sessions{};
        ops o;
        o.ready[0] = boot_bsp;
        assert(!sessions.acquire(4, o));
        assert(!sessions.release(o) && !o.closes);
        o.ready[3] = true; // Timed-out open finally finished.
        o.drained = true;
        assert(!sessions.release(o) && o.closes == 32);
        assert(!sessions.acquire(4, o));
        o.ready[2] = false; // Timed-out close retired before retry.
        assert(sessions.release(o) && sessions.release(o));
        assert(o.ready[0] == boot_bsp && o.ready[1] && o.closes == (boot_bsp ? 32u : 320u));
        o.fail_open = o.fail_close = false;
        o.closes = 0;
        assert(sessions.acquire(4, o) && sessions.release(o) && o.closes == 3210);
    }
}

int main() {
    late_completion();
    rollback(true);
    rollback(false);
}
