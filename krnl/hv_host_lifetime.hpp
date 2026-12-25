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

            template <class Owner>
            Round *begin(Owner &owner, unsigned mask) noexcept {
                if (_round)
                    return nullptr;
                _round = ::new (_storage) Round(owner, mask);
                return _round;
            }

            // Only after all successful launches were joined, or a full drain on retry.
            void joined() noexcept {
                if (_round) {
                    _round->~Round();
                    _round = nullptr;
                }
            }

            template <class Drain>
            bool drain(Drain retired) noexcept {
                if (!retired())
                    return false;
                joined();
                return true;
            }

        private:
            alignas(Round) std::byte _storage[sizeof(Round)]{};
            Round *_round{};
    };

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
