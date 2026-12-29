#pragma once
#include "vmm.hpp"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <thread>

extern "C" bool hv_management_register_service(const hv_instance_service *, void *, const void **);

namespace {
    using namespace syle;
    constexpr int quarantine = -SYLE_GUEST_EQUARANTINED;
    constexpr int busy = -SYLE_GUEST_EBUSY;
    constexpr int invalid = -SYLE_GUEST_EINVAL;
    constexpr int absent = -SYLE_GUEST_ENOENT;
    constexpr int failure = -SYLE_GUEST_EBACKEND;
    constexpr uint64_t split = UINT64_C(1) << 62;
    static_assert(SYLE_GUEST_CREATE == 16 && SYLE_GUEST_CONSOLE_SPACE == 25 &&
                  SYLE_GUEST_CREATE_SECONDARY == 26 && SYLE_GUEST_REAP_SECONDARY == 27 && SYLE_GUEST_ROUND == 28);

    int64_t call(uint64_t op, uint64_t handle = 0, uint64_t arg = 0) {
        return hv_management_call(op, handle, arg);
    }

    struct slot {
        syle::vm_slot *owner{};
        bool acquired{}, prepared{}, fail_acquire{}, fail_release{}, fail_prepare{}, fail_stop{}, fail_drop{}, fail_drain{};
        unsigned starts{}, stops{}, drops{}, drains{}, position{};
        uint64_t create_argument{};
        int result{};
        uint8_t byte{};
        const void *identity{};
    } a, b, c;
    std::atomic<unsigned> sequence{};
    auto &get(void *p) { return *static_cast<slot *>(p); }
    const hv_instance_resources resources{
        [](void *p) {
            auto &s = get(p);
            assert(!s.acquired && (&s == &a || a.acquired));
            if (&s == &c) assert(b.acquired);
            s.acquired = true;
            return int(s.fail_acquire);
        },
        [](void *p) {
            auto &s = get(p);
            assert(s.acquired && !s.prepared && (&s != &a || !b.acquired) && (&s == &c || !c.acquired));
            if (s.fail_release) return 1;
            s.acquired = false;
            return 0;
        }};
    const hv_instance_service service{[](void *p) {
        auto &s = get(p);
        assert(!s.prepared);
        ++s.drains;
        return int(s.fail_drain);
    }};
    const guest_backend backend{
        [](void *p, uint64_t argument) {
            auto &s = get(p);
            const auto profile = argument & SYLE_GUEST_CREATE_PROFILE_MASK;
            s.create_argument = argument;
            assert(!s.prepared && s.acquired && (profile == 1 || (profile == 2 && &s != &b)));
            assert(hv_management_register_service(&service, &s, &s.identity));
            assert(s.identity == &s.owner->arch());
            assert(call(SYLE_GUEST_REAP) == busy && call(SYLE_GUEST_REAP_SECONDARY) == busy);
            s.prepared = true;
            return int(s.fail_prepare);
        },
        [](void *p) {
            auto &s = get(p);
            assert(s.prepared && s.acquired);
            assert(hv_disable() == busy && hv_management_exit() == busy);
            s.position = ++sequence;
            ++s.starts;
            return s.result;
        },
        [](void *p) {
            auto &s = get(p);
            assert(s.prepared);
            ++s.stops;
            return int(s.fail_stop);
        },
        [](void *p) {
            auto &s = get(p);
            assert(s.prepared);
            ++s.drops;
            if (s.fail_drop) return 1;
            s.prepared = false;
            return 0;
        },
        [](void *p, uint8_t byte) { get(p).byte = byte; return 0; },
        [](void *p) { return int(get(p).byte); },
        [](void *) { return 16; }};

}  // namespace
