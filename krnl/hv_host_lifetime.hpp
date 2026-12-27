#pragma once

#include <cstddef>
#include <new>

namespace syle::mach::detail_rt {
    // Serialized management owner. APs only borrow the object via their published step arguments.
    template <class Round>
    class resident_round final {
        public:
            constexpr resident_round() noexcept = default;
            resident_round(const resident_round &) = delete;
            resident_round &operator=(const resident_round &) = delete;

            // Serial AP steps and domain probes borrow resident storage
            // without a parallel round. Probes also run before guest START.
            bool pending() const noexcept { return _round || _borrowed; }

            bool borrow() noexcept {
                if (pending()) return false;
                _borrowed = true;
                return true;
            }

            template <class Owner>
            Round *begin(Owner &owner, unsigned mask) noexcept {
                if (pending())
                    return nullptr;
                _round = ::new (_storage) Round(owner, mask);
                return _round;
            }

            // Only after all successful launches were joined, or a full drain on retry.
            void joined() noexcept {
                _borrowed = false;
                if (_round) {
                    _round->~Round();
                    _round = nullptr;
                }
            }

            template <class Drain>
            bool drain(bool &running, Drain retired) noexcept {
                if (!running && !pending()) return true;
                if (!retired())
                    return false;
                joined();
                running = false;
                return true;
            }

        private:
            alignas(Round) std::byte _storage[sizeof(Round)]{};
            Round *_round{};
            bool _borrowed{};
    };

    // A late dispatcher may post a step to an already scanned AP. A step
    // may itself post a leaf operation (e.g. remote INVEPT). With management
    // admission closed, each sweep retires one level of publishers.
    template <class Drain>
    bool drain_step_workers(Drain &sweep) noexcept {
        return sweep() && sweep();
    }

    template <class Drain>
    bool drain_dispatch(Drain sweep) noexcept {
        return sweep() && drain_step_workers(sweep);
    }

    // Partial acquire owns only its own attempts. A successful acquire adopts the boot sessions
    // for normal shutdown. Release is also called after failed acquire, including failed rollback.
    template <unsigned Capacity>
    class session_ownership final {
        public:
            template <class Ops>
            bool acquire(unsigned count, Ops &ops) noexcept {
                if (_count || !count || count > Capacity)
                    return false;
                _count = count;
                for (unsigned id = 0; id < count; ++id) {
                    if (!ops.online(id))
                        return false;
                    if (ops.active(id))
                        continue;
                    // A failed open may still be in flight. Drain before examining readiness.
                    _held[id] = true;
                    if (!ops.open(id))
                        return false;
                }
                for (unsigned id = 0; id < count; ++id)
                    _held[id] = true;
                return true;
            }

            template <class Ops>
            bool release(Ops &ops) noexcept {
                if (!_count)
                    return true;
                if (!ops.drain())
                    return false;
                for (unsigned i = _count; i; --i) {
                    const auto id = i - 1u;
                    if (!_held[id])
                        continue;
                    // close is idempotent. Even a failed VMXON may own an unreturned page.
                    if (!ops.online(id) || !ops.close(id))
                        return false;
                    _held[id] = false;
                }
                _count = 0;
                return true;
            }

        private:
            unsigned _count{};
            bool _held[Capacity]{};
    };
}  // namespace syle::mach::detail_rt
