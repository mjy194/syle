#include "../hv/abi/cpu_exit.h"

#include <cassert>
#include <cstdio>
#include <initializer_list>

#include "../vm/exit_dispatch.h"

struct fixture {
        uint64_t reason{48}, qualification{128}, length{2};
        uint32_t fail_field{};
        uint64_t vectoring{0x80000020}, interruption{0x80000021};
        unsigned identities{}, reads{};
        bool change_identity{}, optional_forbidden{};
};

static uint64_t identity(void *raw) {
    auto &f = *static_cast<fixture *>(raw);
    return ++f.identities == 2 && f.change_identity ? 0x2000 : 0x1000;
}

static bool read(void *raw, uint32_t field, uint64_t *out) {
    auto &f = *static_cast<fixture *>(raw);
    ++f.reads;
    if (field == f.fail_field)
        return false;
    switch (field) {
        case 0x4402:
            *out = f.reason;
            break;
        case 0x4408:
            *out = f.vectoring;
            break;
        case 0x4404:
            *out = f.interruption;
            break;
        case 0x681e:
            *out = 0x100;
            break;
        case 0x6820:
            *out = 0x202;
            break;
        default:
            assert(!f.optional_forbidden);
            if (field == 0x6400)
                *out = f.qualification;
            else if (field == 0x440c)
                *out = f.length;
            else if (field == 0x2400)
                *out = 0x3000;
            else {
                assert(field == 0x640a);
                *out = 0x4000;
            }
    }
    return true;
}

int main() {
    cpu_exit_snapshot out{};
    fixture f;
    assert(cpu_exit_capture(&out, &f, read, identity));
    assert(out.vmcs == 0x1000 && out.gpa == 0x3000 && out.gla == 0x4000);
    assert(out.valid == (CPU_EXIT_BASIC | CPU_EXIT_EVENTS | CPU_EXIT_QUALIFICATION | CPU_EXIT_GPA | CPU_EXIT_GLA));
    assert(out.vectoring == 0x80000020 && out.interruption == 0x80000021);
    for (auto field : {0x4402u, 0x4408u, 0x4404u, 0x681eu, 0x6820u, 0x6400u, 0x2400u, 0x640au}) {
        f = {};
        f.fail_field = field;
        out.valid = 0xffffffff;
        assert(!cpu_exit_capture(&out, &f, read, identity));
        assert(!out.valid && !out.vmcs && !out.rip);
    }
    f = {};
    f.vectoring = UINT64_C(1) << 32;
    assert(!cpu_exit_capture(&out, &f, read, identity) && !out.valid);
    f = {};
    f.interruption = UINT64_C(1) << 32;
    assert(!cpu_exit_capture(&out, &f, read, identity) && !out.valid);
    f = {};
    f.change_identity = true;
    assert(!cpu_exit_capture(&out, &f, read, identity) && !out.valid);
    f = {};
    f.reason = 1;
    f.optional_forbidden = true;
    assert(cpu_exit_capture(&out, &f, read, identity));
    assert(out.valid == (CPU_EXIT_BASIC | CPU_EXIT_EVENTS) && f.reads == 5 && !out.gpa);
    f = {};
    f.qualification = 0;
    assert(cpu_exit_capture(&out, &f, read, identity) && !(out.valid & CPU_EXIT_GLA));
    f = {};
    f.reason = 10;
    assert(cpu_exit_capture(&out, &f, read, identity) && out.length == 2);
    assert(out.valid == (CPU_EXIT_BASIC | CPU_EXIT_EVENTS | CPU_EXIT_LENGTH));
    f = {};
    f.reason = 10;
    f.length = 16;
    assert(!cpu_exit_capture(&out, &f, read, identity) && !out.valid);
    f = {};
    f.reason = (1u << 31) | 48;
    assert(!cpu_exit_capture(&out, &f, read, identity) && !out.valid);
    assert(!cpu_exit_capture(&out, &f, nullptr, identity) && !out.valid);
    for (auto reason : {0u, 54u}) {
        f = {};
        f.reason = reason;
        assert(cpu_exit_capture(&out, &f, read, identity));
        assert((out.valid & CPU_EXIT_QUALIFICATION) && out.qualification == f.qualification);
        f.fail_field = 0x6400;
        assert(!cpu_exit_capture(&out, &f, read, identity) && !out.valid);
    }
    vm_exit_info info{};
    info.cpu_id = 2;
    info.vmcs = 0x1000;
    info.valid = CPU_EXIT_BASIC | CPU_EXIT_EVENTS;
    info.reason = 7;
    info.vectoring = 0x80000020;
    info.interruption = 0x80000021;
    vm_exit_receipt receipt{};
    assert(vm_exit_receipt_read(&info, 2, 0x1000, &receipt));
    assert(receipt.reason == 7 && receipt.vectoring == 0x80000020 && receipt.interruption == 0x80000021);
    assert(!vm_exit_receipt_read(&info, 1, 0x1000, &receipt) && !receipt.vectoring);
    assert(!vm_exit_receipt_read(&info, 2, 0x2000, &receipt));
    info.valid = CPU_EXIT_BASIC;
    assert(!vm_exit_receipt_read(&info, 2, 0x1000, &receipt));
    info.valid |= CPU_EXIT_EVENTS;
    info.reason = 1u << 31;
    assert(!vm_exit_receipt_read(&info, 2, 0x1000, &receipt));
    std::puts("cpu_exit: transactional snapshot, optional fields and VMCS identity PASS");
}
