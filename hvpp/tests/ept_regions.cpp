#include <cassert>
#include <cstdio>
#include <cstring>

#include "../hv/vmx/vmx_backend.hpp"
#include "../vm/vmem/vmem.hpp"

namespace {
    struct provider {
            alignas(4096) uint64_t data[32][512]{};
            bool live[32]{};
            unsigned allocations{}, frees{}, invalidations{}, fail_allocate{}, fail_map{};
            bool stopped{true}, detached{true}, fail_sync{}, fail_release{};
    };

    unsigned slot(uint64_t pa) {
        assert(pa >= 0x100000 && pa < 0x120000 && !(pa & 4095));
        return (pa - 0x100000) / 4096;
    }

    uint64_t allocate(void *context, unsigned, uint64_t) {
        auto &p = *static_cast<provider *>(context);
        if (++p.allocations == p.fail_allocate)
            return 0;
        for (unsigned i = 0; i < 32; ++i)
            if (!p.live[i]) {
                p.live[i] = true;
                std::memset(p.data[i], 0, 4096);
                return 0x100000 + i * 4096;
            }
        return 0;
    }

    uint64_t *map(void *context, uint64_t pa) {
        auto &p = *static_cast<provider *>(context);
        unsigned i = slot(pa);
        if (p.fail_map && i + 1 == p.fail_map)
            return nullptr;
        return p.live[i] ? p.data[i] : nullptr;
    }

    bool owns(void *context, uint64_t pa) {
        return pa >= 0x100000 && pa < 0x120000 && !(pa & 4095) && static_cast<provider *>(context)->live[slot(pa)];
    }

    bool stopped(void *p) {
        return static_cast<provider *>(p)->stopped;
    }

    bool detached(void *p) {
        return static_cast<provider *>(p)->detached;
    }

    bool invalidate(void *context, uint64_t eptp) {
        auto &p = *static_cast<provider *>(context);
        assert((eptp & 4095) == 0x1e);
        ++p.invalidations;
        return !p.fail_sync;
    }

    bool release(void *context) {
        auto &p = *static_cast<provider *>(context);
        assert(p.stopped && p.detached);
        for (unsigned i = 0; i < 32; ++i)
            if (p.live[i]) {
                if (p.fail_release && i == 1)
                    continue;
                p.live[i] = false;
                ++p.frees;
            }
        return !p.fail_release;
    }

    bool initialize(syle::vmx::ept &e, provider &p, bool large = true) {
        return e.initialize({36, true, true, large, true}, {&p, allocate, map, owns},
                            {&p, stopped, invalidate, detached, release});
    }

    hv_ept_mapping query(syle::vmx::ept &e, uint64_t gpa) {
        hv_ept_mapping m{};
        assert(e.translate(gpa, m) == HV_EPT_OK);
        return m;
    }

    void tables() {
        provider p;
        syle::vmx::ept e;
        assert(initialize(e, p) && !e.ready());
        assert(e.synchronize() && !e.ready());  // Only publish authorizes the first entry.
        assert(e.map(0, 0x400000, 0x400000, 7, 6) == HV_EPT_OK);
        assert(query(e, 0x1234).hpa == 0x401234 && query(e, 0).page_shift == 21);
        assert(e.map(0, 0x900000, 4096, 3, 0) == HV_EPT_CONFLICT);
        assert(e.map((UINT64_C(1) << 48) - 4096, 0, 8192, 3, 0) == HV_EPT_INVALID);
        assert(e.publish() && e.ready() && !p.invalidations);
        p.stopped = false;
        assert(e.protect(4096, 4096, 1) == HV_EPT_INVALID && e.ready());
        p.stopped = true;
        assert(e.protect(4096, 4096, 1) == HV_EPT_OK && !e.ready());
        assert(query(e, 4096).page_shift == 12 && query(e, 4096).permissions == 1);
        assert(query(e, 0).permissions == 7 && query(e, 8192).permissions == 7);
        assert(query(e, 0x200000).page_shift == 21);
        p.fail_sync = true;
        assert(!e.synchronize() && !e.ready() && !p.frees);
        p.fail_sync = false;
        assert(e.synchronize() && e.ready());
        assert(e.unmap(4096, 8192) == HV_EPT_OK);
        hv_ept_mapping unchanged{123, 0, 0, 0};
        assert(e.translate(4096, unchanged) == HV_EPT_ABSENT && unchanged.hpa == 123);
        assert(e.unmap(0, 8192) == HV_EPT_ABSENT && query(e, 0).hpa == 0x400000);
        assert(e.map(4096, 0x900000, 8192, 3, 0) == HV_EPT_OK);
        assert(e.retype(4096, 4096, 1) == HV_EPT_OK && query(e, 4096).memory_type == 1);
        p.detached = false;
        assert(!e.close() && !p.frees);
        p.detached = true;
        p.fail_sync = true;
        assert(!e.close() && !p.frees);
        p.fail_sync = false;
        p.fail_release = true;
        assert(!e.close() && p.frees && e.closed() == false);
        unsigned inv = p.invalidations;
        p.fail_release = false;
        assert(e.close() && e.closed() && p.invalidations == inv);  // Never invalidate a freed root again.
        assert(initialize(e, p, false));
        assert(e.map(0, 0x400000, 0x200000, 3, 6) == HV_EPT_OK && query(e, 0).page_shift == 12);
        assert(e.close());
    }

    void failures() {
        for (unsigned fail = 1; fail <= 4; ++fail) {
            provider p;
            syle::vmx::ept e;
            p.fail_allocate = fail;
            bool opened = initialize(e, p);
            if (fail == 1)
                assert(!opened && e.failed());
            else {
                assert(opened);
                assert(e.map(0, 0x400000, 4096, 7, 6) == HV_EPT_RESOURCE && e.failed() && !e.ready());
            }
            p.fail_allocate = 0;
            assert(e.close());
            for (bool live : p.live)
                assert(!live);
        }
        provider p;
        syle::vmx::ept e;
        assert(initialize(e, p));
        assert(e.map(0, 0x400000, 0x200000, 7, 6) == HV_EPT_OK);
        assert(e.publish());
        p.fail_allocate = p.allocations + 1;
        assert(e.protect(4096, 4096, 1) == HV_EPT_RESOURCE && !e.ready());
        // The unsplit 2M entry remains intact; failed state still forbids execution.
        p.fail_allocate = 0;
        assert(e.close());
        provider bad;
        syle::vmx::ept b;
        bad.fail_map = 1;
        assert(!initialize(b, bad));
        bad.fail_map = 0;
        assert(b.close());
    }

    struct backing {
            uint64_t pages[3];
            bool fail{};
    };

    bool resolve(void *c, uint64_t offset, uint64_t *hpa) {
        auto &b = *static_cast<backing *>(c);
        if (b.fail && offset == 4096)
            return false;
        *hpa = b.pages[offset / 4096];
        return true;
    }

    syle::hv_mmu_rc test_to_mmu_rc(hv_ept_result r) noexcept {
        switch (r) {
            case HV_EPT_OK: return syle::hv_mmu_rc::ok;
            case HV_EPT_INVALID: return syle::hv_mmu_rc::inval;
            case HV_EPT_CONFLICT: return syle::hv_mmu_rc::conflict;
            case HV_EPT_ABSENT: return syle::hv_mmu_rc::miss;
            case HV_EPT_RESOURCE: return syle::hv_mmu_rc::oom;
            default: return syle::hv_mmu_rc::fail;
        }
    }

    constinit const syle::hv_mmu_ops kTestEptMmuOps{
        [](void *ctx, uint64_t gpa, uint64_t hpa, uint64_t sz, uint8_t perm, uint8_t mtype, bool large) noexcept {
            return test_to_mmu_rc(static_cast<syle::vmx::ept *>(ctx)->map(gpa, hpa, sz, perm, mtype, large));
        },
        [](void *ctx, uint64_t gpa, uint64_t sz) noexcept {
            return test_to_mmu_rc(static_cast<syle::vmx::ept *>(ctx)->unmap(gpa, sz));
        },
        [](void *ctx, uint64_t gpa, uint64_t sz, uint8_t perm) noexcept {
            return test_to_mmu_rc(static_cast<syle::vmx::ept *>(ctx)->protect(gpa, sz, perm));
        },
        [](void *ctx, uint64_t gpa, uint64_t sz, uint8_t mtype) noexcept {
            return test_to_mmu_rc(static_cast<syle::vmx::ept *>(ctx)->retype(gpa, sz, mtype));
        },
        [](const void *ctx, uint64_t gpa, syle::hv_mmu_map &out) noexcept {
            hv_ept_mapping m{};
            const auto r = static_cast<const syle::vmx::ept *>(ctx)->translate(gpa, m);
            if (r == HV_EPT_OK)
                out = {m.hpa, static_cast<uint8_t>(m.page_shift), static_cast<uint8_t>(m.permissions),
                       static_cast<uint8_t>(m.memory_type)};
            return test_to_mmu_rc(r);
        },
        [](void *ctx) noexcept { return static_cast<syle::vmx::ept *>(ctx)->can_edit(); },
        [](void *ctx) noexcept { return static_cast<syle::vmx::ept *>(ctx)->synchronize(); },
        [](void *ctx) noexcept { return static_cast<syle::vmx::ept *>(ctx)->publish(); },
        [](void *ctx) noexcept { return static_cast<syle::vmx::ept *>(ctx)->close(); },
        [](const void *ctx) noexcept { return static_cast<const syle::vmx::ept *>(ctx)->ready(); },
        [](const void *ctx) noexcept { return static_cast<const syle::vmx::ept *>(ctx)->failed(); },
        [](const void *ctx) noexcept { return static_cast<const syle::vmx::ept *>(ctx)->closed(); },
        [](const void *ctx) noexcept { return static_cast<const syle::vmx::ept *>(ctx)->eptp() & ~UINT64_C(0xfff); },
    };

    syle::hv_mmu make_test_ept_mmu(syle::vmx::ept &tables) noexcept {
        return syle::hv_mmu(&tables, &kTestEptMmuOps);
    }

    void regions() {
        provider p, q;
        syle::vmx::ept e, other;
        assert(initialize(e, p) && initialize(other, q));
        syle::region_slot slots[8]{}, second[2]{};
        syle::vmem memory(make_test_ept_mmu(e), slots, 8, &p);
        syle::vmem independent(make_test_ept_mmu(other), second, 2, &q);
        backing backing{{0x800000, 0xa00000, 0xc00000}, false};
        syle::mem_region ram{0, 12288, syle::region_kind::ram, 7, 6, {syle::backing_kind::pages, 0, &backing, resolve}};
        assert(memory.add(ram));
        assert(query(e, 4096).hpa == 0xa00000);
        assert(!memory.add(ram) && memory.find(4096)->kind == syle::region_kind::ram);
        syle::mem_region mmio{0x100000, 4096, syle::region_kind::mmio, 0, 0, {}};
        p.stopped = false;
        assert(!memory.add(mmio));
        p.stopped = true;
        assert(memory.add(mmio));
        hv_ept_mapping out{};
        assert(e.translate(mmio.gpa, out) == HV_EPT_ABSENT);
        syle::mem_region reserved{0x200000, 4096, syle::region_kind::reserved,
                                  1,        6,    {syle::backing_kind::contiguous, 0xe00000, nullptr, nullptr}};
        assert(memory.add(reserved) && query(e, reserved.gpa).permissions == 1);  // Kind does not decide access.
        assert(memory.publish() && memory.ready());
        assert(memory.protect(0, 1) && !memory.ready() && memory.find(0)->permissions == 1);
        assert(memory.synchronize());
        p.fail_sync = true;
        assert(!memory.remove(0) && slots[0].occupied && !memory.ready());
        syle::mem_region own{0, 4096, syle::region_kind::ram,
                             3, 6,    {syle::backing_kind::contiguous, 0x2000000, nullptr, nullptr}};
        assert(independent.add(own) && independent.publish());
        p.fail_sync = false;
        assert(memory.close_regions() && memory.closed());
        assert(independent.ready() && query(other, 0).hpa == 0x2000000);
        assert(independent.try_close());
        assert(initialize(e, p));
        backing.fail = true;
        assert(!memory.add(ram) && slots[0].occupied && slots[0].failed && !memory.ready());
        assert(memory.try_close());

        // Verify hv_phys_ext + vmem::map_ram (contiguous, dense & resolver-backed pages) + retype + short aliases.
        assert(initialize(e, p));
        const uint64_t ext_pages[2] = {0x1000000, 0x1200000};
        const uint64_t cb_pages[2] = {0x1800000, 0x1a00000};
        const syle::hv_phys_ext disc_ext{0, 8192, ext_pages};
        const syle::hv_phys_ext cont_ext{0x1400000, 4096, nullptr};
        auto resolve_cb = [](const void *ctx, uint64_t handle, size_t idx, uint64_t &out_hpa) noexcept -> bool {
            if (!ctx || handle != 0x55u || idx >= 2u)
                return false;
            out_hpa = static_cast<const uint64_t *>(ctx)[idx];
            return true;
        };
        const syle::hv_phys_ext cb_ext{0, 8192, nullptr, resolve_cb, cb_pages, 0x55u};
        assert(memory.map_ram(0x400000, disc_ext, 7, 6));
        assert(memory.map_ram(0x500000, cont_ext, 3, 6, false));
        assert(memory.map_ram(0x600000, cb_ext, 7, 6));
        assert(query(e, 0x401000).hpa == 0x1200000 && query(e, 0x500000).hpa == 0x1400000);
        assert(query(e, 0x600000).hpa == 0x1800000 && query(e, 0x601000).hpa == 0x1a00000);
        assert(memory.retype(0x500000, 1) && query(e, 0x500000).memory_type == 1);
        assert(memory.prot(0x500000, 1) && query(e, 0x500000).permissions == 1);
        assert(memory.pub() && memory.ready());
        const uint64_t native_root = make_test_ept_mmu(e).root_pa();
        assert(native_root != 0 && (native_root & 0xfff) == 0 && native_root == (e.eptp() & ~UINT64_C(0xfff)));
        assert(memory.sync() && memory.unmap(0x500000) && !memory.find(0x500000));
        assert(memory.try_close() && memory.closed());
    }
}  // namespace

int main() {
    tables();
    failures();
    regions();
    std::puts(
        "EPT/vmem: four-level maps, large-page split, failure retention, invalidation gates, regions and independent "
        "VMs PASS");
    return 0;
}
