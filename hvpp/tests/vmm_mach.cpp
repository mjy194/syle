#include <new>
#include <cassert>
#include <cstdio>
#include <cstdint>

#include "../mach/mach.hpp"
#include "../vmm.hpp"
#include "../vmm/devmgr.hpp"
#include "../vmm/memmgr.hpp"

constinit syle::memmgr g_constinit_mm;
constinit syle::devmgr g_constinit_dm;
constinit syle::machine g_constinit_mach;

namespace {

    alignas(syle::vmm) unsigned char g_vmm_pool[2][sizeof(syle::vmm)];
    bool g_vmm_used[2]{};

    struct vmm_box {
            unsigned slot{2u};
            syle::vmm *ptr{};

            explicit vmm_box(uint32_t max_cpus) noexcept {
                for (unsigned i = 0; i < 2u; ++i) {
                    if (!g_vmm_used[i]) {
                        g_vmm_used[i] = true;
                        slot = i;
                        ptr = new (static_cast<void *>(g_vmm_pool[i])) syle::vmm(max_cpus);
                        return;
                    }
                }
                assert(false && "vmm_box pool exhausted");
            }

            ~vmm_box() noexcept {
                if (ptr) {
                    ptr->~vmm();
                    ptr = nullptr;
                }
                if (slot < 2u) {
                    g_vmm_used[slot] = false;
                    slot = 2u;
                }
            }

            vmm_box(const vmm_box &) = delete;
            vmm_box &operator=(const vmm_box &) = delete;

            syle::vmm &operator*() noexcept { return *ptr; }
    };

    struct mock_mem_backend {
            uint64_t next_hpa{UINT64_C(0x10000000)};
            unsigned allocs{};
            unsigned frees{};
            bool fail_alloc{};
            syle::free_rc free_mode{syle::free_rc::ok};
    };

    bool mock_alloc(void *raw, uint64_t sz, uint32_t, syle::hv::phys_ext &out) noexcept {
        auto &b = *static_cast<mock_mem_backend *>(raw);
        if (b.fail_alloc)
            return false;
        ++b.allocs;
        out = {b.next_hpa, sz, nullptr};
        b.next_hpa += sz;
        return true;
    }

    syle::free_rc mock_try_free(void *raw, const syle::hv::phys_ext &) noexcept {
        auto &b = *static_cast<mock_mem_backend *>(raw);
        ++b.frees;
        return b.free_mode;
    }

    constexpr syle::mem_backend_ops kMemOps{mock_alloc, mock_try_free};

    struct mock_dev_backend {
            unsigned assigns{};
            unsigned revokes{};
            bool fail_assign{};
            uint16_t assign_irqs{4u};
            syle::free_rc revoke_mode{syle::free_rc::ok};
    };

    bool mock_dev_assign(void *raw, uint16_t, uint8_t, uint16_t &irqs_out) noexcept {
        auto &b = *static_cast<mock_dev_backend *>(raw);
        if (b.fail_assign)
            return false;
        ++b.assigns;
        irqs_out = b.assign_irqs;
        return true;
    }

    syle::free_rc mock_dev_revoke(void *raw, uint16_t, uint8_t) noexcept {
        auto &b = *static_cast<mock_dev_backend *>(raw);
        ++b.revokes;
        return b.revoke_mode;
    }

    constexpr syle::dev_backend_ops kDevOps{mock_dev_assign, mock_dev_revoke};

    struct mock_mmu {
            unsigned maps{};
            unsigned unmaps{};
            unsigned pubs{};
            unsigned syncs{};
            unsigned closes{};
            unsigned fail_map_after{};
            bool fail_pub{};
            bool fail_close{};
            bool closed{};
            bool published{};
            bool failed{};
    };

    syle::hv::mmu_rc mmu_map(void *raw, uint64_t, uint64_t, uint64_t, uint8_t, uint8_t, bool) noexcept {
        auto &m = *static_cast<mock_mmu *>(raw);
        if (m.fail_map_after && m.maps >= m.fail_map_after)
            return syle::hv::mmu_rc::fail;
        ++m.maps;
        return syle::hv::mmu_rc::ok;
    }

    syle::hv::mmu_rc mmu_unmap(void *raw, uint64_t, uint64_t) noexcept {
        ++static_cast<mock_mmu *>(raw)->unmaps;
        return syle::hv::mmu_rc::ok;
    }

    syle::hv::mmu_rc mmu_prot(void *, uint64_t, uint64_t, uint8_t) noexcept {
        return syle::hv::mmu_rc::ok;
    }

    syle::hv::mmu_rc mmu_retype(void *, uint64_t, uint64_t, uint8_t) noexcept {
        return syle::hv::mmu_rc::ok;
    }

    syle::hv::mmu_rc mmu_xlate(const void *, uint64_t, syle::hv::mmu_map &) noexcept {
        return syle::hv::mmu_rc::miss;
    }

    bool mmu_can_edit(void *raw) noexcept {
        const auto &m = *static_cast<mock_mmu *>(raw);
        return !m.closed && !m.failed;
    }

    bool mmu_sync(void *raw) noexcept {
        ++static_cast<mock_mmu *>(raw)->syncs;
        return true;
    }

    bool mmu_pub(void *raw) noexcept {
        auto &m = *static_cast<mock_mmu *>(raw);
        ++m.pubs;
        if (m.fail_pub) {
            m.failed = true;
            return false;
        }
        m.published = true;
        return true;
    }

    bool mmu_try_close(void *raw) noexcept {
        auto &m = *static_cast<mock_mmu *>(raw);
        ++m.closes;
        if (m.fail_close)
            return false;
        m.closed = true;
        return true;
    }

    bool mmu_ready(const void *raw) noexcept {
        const auto &m = *static_cast<const mock_mmu *>(raw);
        return m.published && !m.closed && !m.failed;
    }

    bool mmu_failed(const void *raw) noexcept {
        return static_cast<const mock_mmu *>(raw)->failed;
    }

    bool mmu_closed(const void *raw) noexcept {
        return static_cast<const mock_mmu *>(raw)->closed;
    }

    uint64_t mmu_root_pa(const void *) noexcept {
        return UINT64_C(0x200000);
    }

    constexpr syle::hv::mmu_ops kMmuOps{
        mmu_map,   mmu_unmap,     mmu_prot,   mmu_retype, mmu_xlate, mmu_can_edit, mmu_sync,
        mmu_pub,   mmu_try_close, mmu_ready,  mmu_failed, mmu_closed, mmu_root_pa,
    };

    int stub_prepare(void *, uint64_t) { return 0; }
    int stub_empty(void *) { return 0; }
    constexpr guest_backend kStubBackend{stub_prepare, stub_empty, stub_empty, stub_empty, nullptr, nullptr, nullptr};

    struct counting_guest_backend {
            unsigned prepares{};
            unsigned starts{};
            unsigned stops{};
            unsigned releases{};
    };

    int count_prepare(void *raw, uint64_t) {
        ++static_cast<counting_guest_backend *>(raw)->prepares;
        return 0;
    }

    int count_start(void *raw) {
        ++static_cast<counting_guest_backend *>(raw)->starts;
        return 0;
    }

    int count_stop(void *raw) {
        ++static_cast<counting_guest_backend *>(raw)->stops;
        return 0;
    }

    int count_release(void *raw) {
        ++static_cast<counting_guest_backend *>(raw)->releases;
        return 0;
    }

    constexpr guest_backend kCountingBackend{
        count_prepare, count_start, count_stop, count_release, nullptr, nullptr, nullptr,
    };

    struct stop_gated_dev_backend {
            counting_guest_backend *gb{};
            unsigned revokes{};
            bool running{true};
    };

    bool stop_gated_assign(void *, uint16_t, uint8_t, uint16_t &irqs_out) noexcept {
        irqs_out = 2u;
        return true;
    }

    syle::free_rc stop_gated_revoke(void *raw, uint16_t, uint8_t) noexcept {
        auto &b = *static_cast<stop_gated_dev_backend *>(raw);
        ++b.revokes;
        // Require backend.stop() to have quiesced the VM before DMA revocation succeeds.
        return (b.gb && b.gb->stops > 0) ? syle::free_rc::ok : syle::free_rc::retry;
    }

    constexpr syle::dev_backend_ops kStopGatedDevOps{stop_gated_assign, stop_gated_revoke};

    struct retry_stop_backend {
            unsigned prepares{};
            unsigned starts{};
            unsigned stops{};
            unsigned releases{};
            bool fail_stop{true};
            bool fail_release{false};
            syle::vmm *reenter_vmm{};
            mock_dev_backend *reenter_db{};
            int64_t reenter_reap_rc{0};
    };

    int rs_prepare(void *raw, uint64_t) {
        auto &b = *static_cast<retry_stop_backend *>(raw);
        ++b.prepares;
        if (b.reenter_vmm) {
            if (b.reenter_db) {
                syle::pt_grant pg{};
                assert(b.reenter_vmm->dev().assign(1, 0x0700u, pg));
                b.reenter_db->revoke_mode = syle::free_rc::retry;
                assert(!b.reenter_vmm->dev().try_revoke(1, pg));
                b.reenter_db->revoke_mode = syle::free_rc::ok;
            }
            b.reenter_reap_rc = b.reenter_vmm->call(1, SYLE_GUEST_REAP, 0, 0);
        }
        return 0;
    }

    int rs_start(void *raw) {
        ++static_cast<retry_stop_backend *>(raw)->starts;
        return 0;
    }

    int rs_stop(void *raw) {
        auto &b = *static_cast<retry_stop_backend *>(raw);
        ++b.stops;
        return b.fail_stop ? -1 : 0;
    }

    int rs_release(void *raw) {
        auto &b = *static_cast<retry_stop_backend *>(raw);
        ++b.releases;
        return b.fail_release ? -1 : 0;
    }



    constexpr guest_backend kRetryStopBackend{
        rs_prepare, rs_start, rs_stop, rs_release, nullptr, nullptr, nullptr,
    };




    bool preexisting_pio(void *, uint16_t, uint8_t, bool write, uint64_t &val) noexcept {
        if (!write)
            val = 0x5au;
        return true;
    }

    constexpr syle::dev_ops kPreexistingPioOps{preexisting_pio, nullptr, nullptr, nullptr, nullptr, nullptr};

}  // namespace

int main() {
    // 1. Constinit objects start clean.
    assert(g_constinit_mm.active_count() == 0 && !g_constinit_mm.has_retained());
    assert(g_constinit_dm.registered_count() == 0 && !g_constinit_dm.has_retained());
    assert(!g_constinit_mach.built() && !g_constinit_mach.failed());

    // 2. memmgr: alloc, try_free, retry quarantine -> reap, locked quarantine.
    syle::memmgr mm;
    mock_mem_backend mb{};
    assert(mm.bind_backend(kMemOps, &mb));
    syle::mem_grant g1{}, g2{};
    assert(!mm.alloc(0, 4096, 0, g1));  // invalid vm_id
    assert(!mm.alloc(1, 100, 0, g1));   // unaligned
    assert(mm.alloc(1, 0x200000, 0, g1) && g1.id != 0 && mm.active_count(1) == 1);
    assert(mm.alloc(1, 0x100000, 0, g2) && g2.id != g1.id && mm.active_count(1) == 2);

    mb.free_mode = syle::free_rc::retry;
    assert(!mm.try_free(1, g1) && g1.id == 0);
    assert(mm.has_retained(1) && mm.stats(1).pending == 1 && mm.stats(1).locked == 0);
    assert(!mm.reap(1) && mm.stats(1).pending == 1);
    mb.free_mode = syle::free_rc::ok;
    assert(mm.reap(1) && !mm.has_retained(1) && mm.stats(1).pending == 0);

    mb.free_mode = syle::free_rc::locked;
    assert(!mm.try_free(1, g2) && g2.id == 0);
    assert(mm.has_retained(1) && mm.stats(1).locked == 1 && mm.stats(1).locked_bytes == 0x100000);
    assert(!mm.reap(1) && mm.stats(1).locked == 1);

    // 3. devmgr: atomic registration, policy blocks host_reserved/boot, assign/revoke/quarantine/reap.
    syle::devmgr dm;
    mock_dev_backend db{};
    assert(dm.bind_backend(kDevOps, &db));
    const syle::dev_desc dup_devs[2] = {{0x0100u, 0, 0x020000u, 0}, {0x0100u, 0, 0x020000u, 0}};
    assert(!dm.reg(dup_devs, 2) && dm.registered_count() == 0);  // atomic rollback

    const syle::dev_desc host_devs[3] = {
        {0x0010u, 0, 0x010802u, syle::dev_desc::kFlagBoot},
        {0x0020u, 0, 0x0c0330u, syle::dev_desc::kFlagHostReserved},
        {0x0100u, 0, 0x020000u, syle::dev_desc::kFlagMsi | syle::dev_desc::kFlagDma},
    };
    assert(dm.reg(host_devs, 3) && dm.registered_count() == 3);
    syle::pt_grant pg{};
    assert(!dm.assign(1, 0x0010u, pg));  // boot device blocked by policy
    assert(!dm.assign(1, 0x0020u, pg));  // host_reserved blocked by policy
    assert(dm.assign(1, 0x0100u, pg) && pg.bdf == 0x0100u && pg.gslot == 0 && pg.irqs == 4u);
    assert(!dm.assign(2, 0x0100u, pg));  // already assigned

    db.revoke_mode = syle::free_rc::retry;
    assert(!dm.try_revoke(1, pg) && pg.bdf == 0);
    assert(dm.has_retained(1) && dm.stats(1).pending == 1);
    db.revoke_mode = syle::free_rc::ok;
    assert(dm.reap(1) && !dm.has_retained(1) && dm.assigned_count() == 0);

    // 4. End-to-end 4-layer assembly: memmgr + devmgr + hv + machine -> vm (vmem + bus), reset,
    //    DMA-first reverse teardown with transient failure retry.
    syle::memmgr mm2;
    mock_mem_backend mb2{};
    assert(mm2.bind_backend(kMemOps, &mb2));
    syle::hv arch{};
    syle::vm guest{};
    mock_mmu mmu_state{};
    syle::hv::mmu stage2(&mmu_state, &kMmuOps);
    int machine_token = 1;
    assert(guest.bind_memory(stage2, &machine_token));

    static const uint8_t fake_fw[4096]{};
    const uint16_t bdfs[1] = {0x0100u};
    syle::mach_cfg cfg{};
    cfg.vcpus = 2;
    cfg.ram_sz = UINT64_C(0x300000);      // 3 MiB total
    cfg.mmio_base = UINT64_C(0x200000);   // 2 MiB Low RAM
    cfg.mmio_sz = UINT64_C(0x100000);     // 1 MiB MMIO hole -> 1 MiB High RAM at 0x300000
    cfg.fw_img = fake_fw;
    cfg.fw_sz = sizeof(fake_fw);
    cfg.pci_pt = true;
    cfg.pt_bdfs = bdfs;
    cfg.pt_count = 1;

    syle::machine m;
    assert(m.build(cfg, mm2, dm, arch, guest, 7));
    assert(m.built() && !m.failed());
    assert(m.low_ram_size() == UINT64_C(0x200000));
    assert(m.high_ram_base() == UINT64_C(0x300000) && m.high_ram_size() == UINT64_C(0x100000));
    assert(m.fw_gpa() == UINT64_C(0xfffff000));
    assert(m.pt_assigned_count() == 1 && dm.assigned_count(7) == 1 && mm2.active_count(7) == 3);
    assert(guest.memory()->ready());
    // Firmware stubs were wired onto vm::devs().
    uint64_t val = 0;
    assert(guest.devs().pio(0x92u, 1u, false, val) && val == 2u);
    assert(guest.devs().mmio(UINT64_C(0xfed40000), 1u, false, val) && val == 0xffu);

    // Warm reset syncs Stage-2 MMU.
    assert(m.reset(guest) && mmu_state.syncs >= 1);

    // Reverse teardown: if DMA revoke fails transiently, Stage-2 MMU is NOT closed and HPA is NOT freed yet!
    db.revoke_mode = syle::free_rc::retry;
    const unsigned frees_before = mb2.frees;
    const unsigned closes_before = mmu_state.closes;
    assert(!m.try_teardown(mm2, dm, guest));
    assert(m.failed() && dm.has_retained(7));
    assert(mmu_state.closes == closes_before);
    assert(mb2.frees == frees_before);

    // Once DMA revoke succeeds, retry closes Stage-2 MMU and frees all 3 host memory extents.
    db.revoke_mode = syle::free_rc::ok;
    assert(m.try_teardown(mm2, dm, guest));
    assert(!m.built() && !m.failed() && !dm.has_retained(7) && !mm2.has_retained(7));
    assert(mm2.active_count(7) == 0 && mmu_state.closed && mb2.frees == frees_before + 3);
    assert(guest.unbind_memory());

    // 5. vmm::mem() / dev() / arch() wiring and quarantine-gated vmm::disable(),
    //    including DMA-before-memory ordering (memmgr MUST NOT reap while devmgr is retained/assigned).
    {
        vmm_box root_box(1);
        auto &root = *root_box;
        int tok = 1;
        assert(root.initialize(1, &kStubBackend, &tok, nullptr, nullptr));
        assert(root.enable() == 0);
        mock_mem_backend vmb{};
        mock_dev_backend vdb{};
        assert(root.mem().bind_backend(kMemOps, &vmb));
        assert(root.dev().bind_backend(kDevOps, &vdb));
        const syle::dev_desc vdev = {0x0200u, 0, 0x020000u, syle::dev_desc::kFlagDma};
        assert(root.dev().reg(&vdev, 1));

        syle::mem_grant vg{};
        syle::pt_grant vpg{};
        assert(root.mem().alloc(1, 4096, 0, vg));
        assert(root.dev().assign(1, 0x0200u, vpg));

        // Quarantine both a memory grant and a DMA device; make memory backend ready to free
        // while DMA revoke is still retrying. vmm::disable() must NOT reap/free memory yet!
        vmb.free_mode = syle::free_rc::retry;
        assert(!root.mem().try_free(1, vg));
        vdb.revoke_mode = syle::free_rc::retry;
        assert(!root.dev().try_revoke(1, vpg));
        assert(root.mem().has_retained(1) && root.dev().has_retained(1));

        vmb.free_mode = syle::free_rc::ok;
        const unsigned mem_frees_before = vmb.frees;
        assert(root.disable() == -SYLE_GUEST_EQUARANTINED);
        assert(vmb.frees == mem_frees_before);
        assert(root.mem().has_retained(1) && root.dev().has_retained(1));

        // Once DMA revoke succeeds, vmm::disable() reaps devmgr first, then memmgr, and succeeds.
        vdb.revoke_mode = syle::free_rc::ok;
        assert(root.disable() == 0);
        assert(!root.dev().has_retained(1) && !root.mem().has_retained(1));
        assert(vmb.frees == mem_frees_before + 1);
        assert(root.shutdown() == 0);
    }

    // 6. Regression: all-zero pt_grant (bdf=0, gslot=0, irqs=0) must be tracked explicitly and revoked.
    {
        syle::memmgr mm3;
        mock_mem_backend mb3{};
        assert(mm3.bind_backend(kMemOps, &mb3));
        syle::devmgr dm3;
        mock_dev_backend db3{};
        db3.assign_irqs = 0u;
        assert(dm3.bind_backend(kDevOps, &db3));
        const syle::dev_desc zero_dev = {0x0000u, 0, 0x060000u, syle::dev_desc::kFlagDma};
        assert(dm3.reg(&zero_dev, 1));

        syle::hv arch3{};
        syle::vm guest3{};
        mock_mmu mmu3{};
        syle::hv::mmu stage2_3(&mmu3, &kMmuOps);
        int tok3 = 1;
        assert(guest3.bind_memory(stage2_3, &tok3));

        const uint16_t zero_bdf[1] = {0x0000u};
        syle::mach_cfg cfg3{};
        cfg3.vcpus = 1;
        cfg3.ram_sz = UINT64_C(0x100000);
        cfg3.pci_pt = true;
        cfg3.pt_bdfs = zero_bdf;
        cfg3.pt_count = 1;

        syle::machine m3;
        assert(m3.build(cfg3, mm3, dm3, arch3, guest3, 9));
        assert(m3.pt_assigned_count() == 1 && dm3.assigned_count(9) == 1);

        // Revoke failure on all-zero grant must block Stage-2 close & memory free.
        db3.revoke_mode = syle::free_rc::retry;
        assert(!m3.try_teardown(mm3, dm3, guest3));
        assert(m3.failed() && dm3.has_retained(9) && !mmu3.closed && mb3.frees == 0);

        // Retry once revoke succeeds closes Stage-2 and frees memory.
        db3.revoke_mode = syle::free_rc::ok;
        assert(m3.try_teardown(mm3, dm3, guest3));
        assert(!m3.built() && !m3.failed() && dm3.assigned_count(9) == 0 && !dm3.has_retained(9));
        assert(mmu3.closed && mb3.frees == 1);
        assert(guest3.unbind_memory());
    }

    // 7. Regression: rollback_partial() on build() failure must NOT wipe pre-existing bus routes.
    {
        syle::memmgr mm4;
        mock_mem_backend mb4{};
        assert(mm4.bind_backend(kMemOps, &mb4));
        syle::devmgr dm4;
        mock_dev_backend db4{};
        assert(dm4.bind_backend(kDevOps, &db4));
        syle::hv arch4{};
        syle::vm guest4{};
        mock_mmu mmu4{};
        syle::hv::mmu stage2_4(&mmu4, &kMmuOps);
        int tok4 = 1;
        assert(guest4.bind_memory(stage2_4, &tok4));

        // Pre-register a route on PIO 0x92 so register_firmware_stubs() conflicts and fails build().
        int pre_tok = 1;
        assert(guest4.devs().register_pio(0x92u, 1u, &pre_tok, &kPreexistingPioOps));

        syle::mach_cfg cfg4{};
        cfg4.vcpus = 1;
        cfg4.ram_sz = UINT64_C(0x100000);

        syle::machine m4;
        assert(!m4.build(cfg4, mm4, dm4, arch4, guest4, 11));
        assert(!m4.built() && !m4.failed());
        assert(mm4.active_count(11) == 0 && !mm4.has_retained(11));

        // The pre-existing PIO route on 0x92 MUST still be intact!
        uint64_t pre_val = 0;
        assert(guest4.devs().pio(0x92u, 1u, false, pre_val) && pre_val == 0x5au);
        assert(guest4.devs().try_close_all());
        assert(guest4.memory()->try_close());
        assert(guest4.unbind_memory());
    }


    // 8. Regression: real CREATE->START lifecycle with counting guest_backend;
    //    shared device-ownership gate blocks DESTROY, REAP, disable() (release == 0!)
    //    and EMPTY-slot CREATE reuse while any passthrough device is assigned or retained.
    {
        vmm_box root_box(1);
        auto &root = *root_box;
        counting_guest_backend gb{};
        assert(root.initialize(1, &kCountingBackend, &gb, nullptr, nullptr));
        assert(root.enable() == 0);
        mock_mem_backend vmb{};
        mock_dev_backend vdb{};
        assert(root.mem().bind_backend(kMemOps, &vmb));
        assert(root.dev().bind_backend(kDevOps, &vdb));
        const syle::dev_desc vdev = {0x0300u, 0, 0x020000u, syle::dev_desc::kFlagDma};
        assert(root.dev().reg(&vdev, 1));

        // 8a. CREATE blocked while a stale device is still retained on an EMPTY VM slot.
        syle::pt_grant stale{};
        assert(root.dev().assign(1, 0x0300u, stale));
        vdb.revoke_mode = syle::free_rc::retry;
        assert(!root.dev().try_revoke(1, stale));
        assert(root.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == -SYLE_GUEST_EQUARANTINED);
        assert(gb.prepares == 0);
        vdb.revoke_mode = syle::free_rc::ok;

        // 8b. Once device can reap, CREATE -> START succeeds.
        const int64_t h1 = root.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h1 > 0 && gb.prepares == 1 && gb.releases == 0);
        assert(root.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h1), 0) == 0 && gb.starts == 1);

        // Assign and quarantine device; DESTROY and REAP must return EQUARANTINED with 0 releases.
        syle::pt_grant gdev{};
        assert(root.dev().assign(1, 0x0300u, gdev));
        assert(root.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h1), 0) == -SYLE_GUEST_EQUARANTINED);
        assert(root.call(1, SYLE_GUEST_REAP, 0, 0) == -SYLE_GUEST_EQUARANTINED);
        assert(gb.releases == 0);

        vdb.revoke_mode = syle::free_rc::retry;
        assert(!root.dev().try_revoke(1, gdev));
        assert(root.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h1), 0) == -SYLE_GUEST_EQUARANTINED);
        assert(root.call(1, SYLE_GUEST_REAP, 0, 0) == -SYLE_GUEST_EQUARANTINED);
        assert(gb.releases == 0);

        // Once device revoke succeeds, DESTROY reaps device, calls backend.release once, and allows new CREATE.
        vdb.revoke_mode = syle::free_rc::ok;
        assert(root.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h1), 0) == 0);
        assert(gb.releases == 1 && !root.dev().has_retained(1) && root.dev().assigned_count(1) == 0);

        const int64_t h2 = root.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h2 > h1 && gb.prepares == 2);
        assert(root.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h2), 0) == 0 && gb.starts == 2);

        // 8c. On disable() path with retained device + ready-to-free memory:
        //     backend.release() MUST remain 1 (zero new calls) and memmgr MUST NOT reap.
        syle::mem_grant gmem{};
        syle::pt_grant gdev2{};
        assert(root.mem().alloc(1, 4096, 0, gmem));
        assert(root.dev().assign(1, 0x0300u, gdev2));
        vmb.free_mode = syle::free_rc::retry;
        assert(!root.mem().try_free(1, gmem));
        vdb.revoke_mode = syle::free_rc::retry;
        assert(!root.dev().try_revoke(1, gdev2));
        vmb.free_mode = syle::free_rc::ok;
        const unsigned mem_frees = vmb.frees;

        assert(root.disable() == -SYLE_GUEST_EQUARANTINED);
        assert(gb.releases == 1 && vmb.frees == mem_frees);

        // Once device revoke succeeds, disable() reaps device, calls backend.release (2), and frees memory.
        vdb.revoke_mode = syle::free_rc::ok;
        assert(root.disable() == 0);
        assert(gb.releases == 2 && vmb.frees == mem_frees + 1);
        assert(root.shutdown() == 0);
    }


    // 9. Regression: unsupported CREATE must fail with -SYLE_GUEST_EINVAL BEFORE touching
    //    devmgr (zero reap/revoke side effects even when a retained device is ready to reap).
    {
        vmm_box root_box(1);
        auto &root = *root_box;
        counting_guest_backend gb{};
        assert(root.initialize(1, &kCountingBackend, &gb, nullptr, nullptr));
        assert(root.enable() == 0);
        mock_dev_backend vdb{};
        assert(root.dev().bind_backend(kDevOps, &vdb));
        const syle::dev_desc vdev = {0x0400u, 0, 0x020000u, syle::dev_desc::kFlagDma};
        assert(root.dev().reg(&vdev, 1));

        syle::pt_grant stale{};
        assert(root.dev().assign(1, 0x0400u, stale));
        vdb.revoke_mode = syle::free_rc::retry;
        assert(!root.dev().try_revoke(1, stale));
        const unsigned revokes_before = vdb.revokes;

        // Invalid profile while device is quarantined -> must return -EINVAL, not -EQUARANTINED.
        assert(root.call(1, SYLE_GUEST_CREATE, 0, UINT64_C(0xdeadbeef)) == -SYLE_GUEST_EINVAL);
        assert(vdb.revokes == revokes_before && gb.prepares == 0 && root.dev().has_retained(1));

        // Even when backend is ready to revoke, invalid CREATE must NOT reap/clear the device.
        vdb.revoke_mode = syle::free_rc::ok;
        assert(root.call(1, SYLE_GUEST_CREATE, 0, UINT64_C(0xdeadbeef)) == -SYLE_GUEST_EINVAL);
        assert(vdb.revokes == revokes_before && gb.prepares == 0 && root.dev().has_retained(1));

        assert(root.dev().reap(1) && !root.dev().has_retained(1));
        assert(root.shutdown() == 0);
    }

    // 10. Regression: disable() / DESTROY / REAP must STOP a running guest BEFORE revoking
    //     passthrough devices, and public STOP must remain allowed while DRAINING.
    {
        vmm_box root_box(1);
        auto &root = *root_box;
        counting_guest_backend gb{};
        assert(root.initialize(1, &kCountingBackend, &gb, nullptr, nullptr));
        assert(root.enable() == 0);
        stop_gated_dev_backend sdb{&gb};
        assert(root.dev().bind_backend(kStopGatedDevOps, &sdb));
        const syle::dev_desc vdev = {0x0500u, 0, 0x020000u, syle::dev_desc::kFlagDma};
        assert(root.dev().reg(&vdev, 1));

        const int64_t h1 = root.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h1 > 0);
        assert(root.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h1), 0) == 0);
        syle::pt_grant pg1{};
        assert(root.dev().assign(1, 0x0500u, pg1));
        // Initial revoke while guest is still running fails -> quarantined/retained.
        assert(!root.dev().try_revoke(1, pg1) && root.dev().has_retained(1) && sdb.revokes == 1);

        // disable() stops the running guest first (stops == 1), which allows stop-gated
        // device revocation to succeed on reap and then completes release().
        assert(root.disable() == 0);
        assert(gb.stops == 1 && sdb.revokes == 2 && gb.releases == 1);
        assert(!root.dev().has_retained(1) && root.dev().assigned_count(1) == 0);

        assert(root.shutdown() == 0);

        // Also verify DRAINING permits explicit STOP when a retained device keeps disable() quarantined.
        vmm_box root2_box(1);
        auto &root2 = *root2_box;
        counting_guest_backend gb2{};
        assert(root2.initialize(1, &kCountingBackend, &gb2, nullptr, nullptr));
        assert(root2.enable() == 0);
        mock_dev_backend vdb2{};
        assert(root2.dev().bind_backend(kDevOps, &vdb2));
        assert(root2.dev().reg(&vdev, 1));
        const int64_t h2 = root2.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h2 > 0 && root2.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h2), 0) == 0);
        syle::pt_grant pg2{};
        assert(root2.dev().assign(1, 0x0500u, pg2));
        vdb2.revoke_mode = syle::free_rc::retry;
        assert(!root2.dev().try_revoke(1, pg2));
        assert(root2.disable() == -SYLE_GUEST_EQUARANTINED);
        assert(gb2.stops == 1 && gb2.releases == 0);
        assert(root2.call(1, SYLE_GUEST_STOP, static_cast<uint64_t>(h2), 0) == 0);
        vdb2.revoke_mode = syle::free_rc::ok;
        assert(root2.disable() == 0);
        assert(gb2.releases == 1 && root2.shutdown() == 0);
    }


    // 11. Regression: transient backend.stop() failure quarantines VM, then retry via
    //     STOP or disable() retries quiesce -> backend.stop() succeeds -> device revokes
    //     -> backend.release() succeeds.
    {
        vmm_box root_box(1);
        auto &root = *root_box;
        retry_stop_backend rsb{};
        assert(root.initialize(1, &kRetryStopBackend, &rsb, nullptr, nullptr));
        assert(root.enable() == 0);
        mock_dev_backend vdb{};
        assert(root.dev().bind_backend(kDevOps, &vdb));
        const syle::dev_desc vdev = {0x0600u, 0, 0x020000u, syle::dev_desc::kFlagDma};
        assert(root.dev().reg(&vdev, 1));

        const int64_t h1 = root.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h1 > 0 && root.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h1), 0) == 0);
        syle::pt_grant pg{};
        assert(root.dev().assign(1, 0x0600u, pg));
        vdb.revoke_mode = syle::free_rc::retry;
        assert(!root.dev().try_revoke(1, pg));

        // First disable(): backend.stop fails transiently -> EQUARANTINED, zero revokes/releases.
        const unsigned revokes0 = vdb.revokes;
        assert(root.disable() == -SYLE_GUEST_EQUARANTINED);
        assert(rsb.stops == 1 && vdb.revokes == revokes0 && rsb.releases == 0);

        // Backend recovers; explicit STOP in DRAINING retries stop and succeeds, then disable()
        // revokes the retained device and releases the guest.
        rsb.fail_stop = false;
        assert(root.call(1, SYLE_GUEST_STOP, static_cast<uint64_t>(h1), 0) == 0);
        assert(rsb.stops == 2 && rsb.releases == 0);
        vdb.revoke_mode = syle::free_rc::ok;
        assert(root.disable() == 0);
        assert(vdb.revokes == revokes0 + 1 && rsb.releases == 1 && !root.dev().has_retained(1));
        assert(root.shutdown() == 0);

        // Also verify direct disable() retry after transient stop failure (without explicit STOP).
        vmm_box root2_box(1);
        auto &root2 = *root2_box;
        retry_stop_backend rsb2{};
        assert(root2.initialize(1, &kRetryStopBackend, &rsb2, nullptr, nullptr));
        assert(root2.enable() == 0);
        mock_dev_backend vdb2{};
        assert(root2.dev().bind_backend(kDevOps, &vdb2));
        assert(root2.dev().reg(&vdev, 1));
        const int64_t h2 = root2.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h2 > 0 && root2.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h2), 0) == 0);
        syle::pt_grant pg2{};
        assert(root2.dev().assign(1, 0x0600u, pg2));
        vdb2.revoke_mode = syle::free_rc::retry;
        assert(!root2.dev().try_revoke(1, pg2));
        assert(root2.disable() == -SYLE_GUEST_EQUARANTINED && rsb2.stops == 1 && rsb2.releases == 0);
        rsb2.fail_stop = false;
        vdb2.revoke_mode = syle::free_rc::ok;
        assert(root2.disable() == 0);
        assert(rsb2.stops == 2 && vdb2.revokes == 2 && rsb2.releases == 1 && !root2.dev().has_retained(1));
        assert(root2.shutdown() == 0);
    }

    // 12. Regression: synchronous REAP re-entering from CREATE prepare() must fail with
    //     -SYLE_GUEST_EBUSY with ZERO device-reap/revoke callbacks even with a reapable device.
    {
        vmm_box root_box(1);
        auto &root = *root_box;
        mock_dev_backend vdb{};
        retry_stop_backend rsb{};
        rsb.fail_stop = false;
        rsb.reenter_vmm = &root;
        rsb.reenter_db = &vdb;
        assert(root.initialize(1, &kRetryStopBackend, &rsb, nullptr, nullptr));
        assert(root.enable() == 0);
        assert(root.dev().bind_backend(kDevOps, &vdb));
        const syle::dev_desc vdev = {0x0700u, 0, 0x020000u, syle::dev_desc::kFlagDma};
        assert(root.dev().reg(&vdev, 1));

        const int64_t h = root.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h > 0 && rsb.reenter_reap_rc == -SYLE_GUEST_EBUSY);
        assert(vdb.revokes == 1 && root.dev().has_retained(1));
        assert(root.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h), 0) == 0);
        assert(vdb.revokes == 2 && !root.dev().has_retained(1));
        assert(root.shutdown() == 0);
    }

    // 13. Regression: release_retry and teardown_retry stay quarantined (rejecting STOP and START)
    //     and resume from the unfinished dispose stage without double-stopping or double-releasing.
    {
        // 13a. backend.release() fails -> release_retry: STOP and START both return -EQUARANTINED,
        //      and retry DESTROY resumes at release() without calling backend.stop() again.
        vmm_box root_box(1);
        auto &root = *root_box;
        retry_stop_backend rsb{};
        rsb.fail_stop = false;
        rsb.fail_release = true;
        assert(root.initialize(1, &kRetryStopBackend, &rsb, nullptr, nullptr));
        assert(root.enable() == 0);
        const int64_t h1 = root.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h1 > 0 && root.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h1), 0) == 0);
        assert(root.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h1), 0) == -SYLE_GUEST_EQUARANTINED);
        assert(rsb.stops == 1 && rsb.releases == 1);
        assert(root.call(1, SYLE_GUEST_STOP, static_cast<uint64_t>(h1), 0) == -SYLE_GUEST_EQUARANTINED);
        assert(root.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h1), 0) == -SYLE_GUEST_EQUARANTINED);
        assert(rsb.stops == 1 && rsb.starts == 1);
        rsb.fail_release = false;
        assert(root.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h1), 0) == 0);
        assert(rsb.stops == 1 && rsb.releases == 2);
        assert(root.shutdown() == 0);

    }

    // 14. Regression: synchronous device reap callback during REAP/DESTROY cannot re-enter
    //     management or operational VMM commands (_transitioning serializes the full pre-drain).
    {
        struct reentrant_dev {
                syle::vmm *owner{};
                int64_t handle{};
                unsigned revoke_calls{};
                int64_t reentry_status_rc{};
                int64_t reentry_destroy_rc{};
                int64_t reentry_disable_rc{};
                int64_t reentry_reap_rc{};
                bool reentry_service_ok{true};
                bool reentry_unbind_ok{true};
        } rd{};
        vmm_box root_box(1);
        auto &root = *root_box;
        rd.owner = &root;
        counting_guest_backend gb{};
        assert(root.initialize(1, &kCountingBackend, &gb, nullptr, nullptr));
        assert(root.enable() == 0);
        const int64_t h = root.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h > 0);
        rd.handle = h;

        const syle::dev_backend_ops dev_ops{
            [](void *, uint16_t, uint8_t, uint16_t &irqs) noexcept -> bool {
                irqs = 1;
                return true;
            },
            [](void *raw, uint16_t, uint8_t) noexcept -> syle::free_rc {
                auto &r = *static_cast<reentrant_dev *>(raw);
                ++r.revoke_calls;
                if (r.revoke_calls == 1)
                    return syle::free_rc::retry;
                r.reentry_status_rc = r.owner->call(1, SYLE_GUEST_STATUS, static_cast<uint64_t>(r.handle), 0);
                r.reentry_destroy_rc = r.owner->call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(r.handle), 0);
                r.reentry_disable_rc = r.owner->disable();
                r.reentry_reap_rc = r.owner->call(1, SYLE_GUEST_REAP, 0, 0);
                const void *id = nullptr;
                const hv_instance_service svc{[](void *) noexcept -> int { return 0; }};
                r.reentry_service_ok = r.owner->register_service(&svc, nullptr, &id);
                r.reentry_unbind_ok = r.owner->unbind_devices();
                return syle::free_rc::ok;
            },
        };
        const syle::dev_desc desc{0x0800u, 0, 0x020000u, syle::dev_desc::kFlagMsi};
        assert(root.dev().bind_backend(dev_ops, &rd));
        assert(root.dev().reg(&desc, 1));
        syle::pt_grant grant{};
        assert(root.dev().assign(1, 0x0800u, grant));
        assert(!root.dev().try_revoke(1, grant));

        assert(root.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h), 0) == 0);
        assert(rd.revoke_calls == 2);
        assert(rd.reentry_status_rc == -SYLE_GUEST_EBUSY);
        assert(rd.reentry_destroy_rc == -SYLE_GUEST_EBUSY);
        assert(rd.reentry_disable_rc == -SYLE_GUEST_EBUSY);
        assert(rd.reentry_reap_rc == -SYLE_GUEST_EBUSY && !rd.reentry_service_ok && !rd.reentry_unbind_ok);
        assert(root.shutdown() == 0);
    }

    // 15. Regression: vmm::disable() (with _transitioning=true) must allow backend.release()
    //     to call vmm::unbind_devices(), both on initial disable and on retry after quarantine.
    {
        struct unbind_ctx {
                syle::vmm *owner{};
                unsigned releases{};
                unsigned unbind_oks{};
                bool fail_release{true};
        } uc{};
        static const guest_backend kUnbindBackend{
            [](void *, uint64_t) { return 0; },
            [](void *) { return 0; },
            [](void *) { return 0; },
            [](void *raw) {
                auto &c = *static_cast<unbind_ctx *>(raw);
                ++c.releases;
                if (c.owner->unbind_devices())
                    ++c.unbind_oks;
                return c.fail_release ? -1 : 0;
            },
            nullptr,
            nullptr,
            nullptr,
        };
        vmm_box root_box(1);
        auto &root = *root_box;
        uc.owner = &root;
        assert(root.initialize(1, &kUnbindBackend, &uc, nullptr, nullptr));
        assert(root.enable() == 0);
        const int64_t h = root.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h > 0 && root.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h), 0) == 0);
        assert(root.disable() == -SYLE_GUEST_EQUARANTINED);
        assert(uc.releases == 1 && uc.unbind_oks == 1);
        uc.fail_release = false;
        assert(root.disable() == 0);
        assert(uc.releases == 2 && uc.unbind_oks == 2);
        assert(root.shutdown() == 0);
    }

    // 16. Regression: partial mid-region map_ram() failure in machine::build() must NOT
    //     release backing before Stage-2 cleanup; rollback_partial() retains ownership and
    //     try_teardown() closes Stage-2 first before freeing the backing.
    {
        struct discrete_mem_backend {
                uint64_t pages[2]{UINT64_C(0x20000000), UINT64_C(0x20001000)};
                unsigned allocs{};
                unsigned frees{};
        } dmb{};
        const syle::mem_backend_ops discrete_ops{
            [](void *raw, uint64_t sz, uint32_t, syle::hv::phys_ext &out) noexcept -> bool {
                auto &b = *static_cast<discrete_mem_backend *>(raw);
                if (sz != 8192u)
                    return false;
                ++b.allocs;
                out = {0, sz, b.pages};
                return true;
            },
            [](void *raw, const syle::hv::phys_ext &) noexcept -> syle::free_rc {
                ++static_cast<discrete_mem_backend *>(raw)->frees;
                return syle::free_rc::ok;
            },
        };
        syle::memmgr mm5;
        assert(mm5.bind_backend(discrete_ops, &dmb));
        syle::devmgr dm5;
        mock_dev_backend db5{};
        assert(dm5.bind_backend(kDevOps, &db5));
        syle::hv arch5{};
        syle::vm guest5{};
        mock_mmu mmu5{};
        mmu5.fail_map_after = 1;
        syle::hv::mmu stage2_5(&mmu5, &kMmuOps);
        int tok5 = 1;
        assert(guest5.bind_memory(stage2_5, &tok5));

        syle::mach_cfg cfg5{};
        cfg5.vcpus = 1;
        cfg5.ram_sz = 8192u;

        syle::machine m5;
        assert(!m5.build(cfg5, mm5, dm5, arch5, guest5, 12));
        assert(!m5.built() && m5.failed());
        assert(mmu5.maps == 1 && dmb.allocs == 1 && dmb.frees == 0);
        assert(mm5.active_count(12) == 1 && !mmu5.closed);

        assert(m5.try_teardown(mm5, dm5, guest5));
        assert(!m5.built() && !m5.failed() && mmu5.closed && dmb.frees == 1);
        assert(mm5.active_count(12) == 0 && !mm5.has_retained(12));
        assert(guest5.unbind_memory());
    }

    // 17. Regression: pre-existing overlapping vmem region rejected before registration
    //     must NOT be unmapped by machine::build() rollback_partial(), while any earlier
    //     region actually mapped by this build() IS unmapped and its backing is freed.
    {
        syle::memmgr mm6;
        mock_mem_backend mb6{};
        assert(mm6.bind_backend(kMemOps, &mb6));
        syle::devmgr dm6;
        mock_dev_backend db6{};
        assert(dm6.bind_backend(kDevOps, &db6));
        syle::hv arch6{};
        syle::vm guest6{};
        mock_mmu mmu6{};
        syle::hv::mmu stage2_6(&mmu6, &kMmuOps);
        int tok6 = 1;
        assert(guest6.bind_memory(stage2_6, &tok6));

        // 17a. Pre-existing region at GPA 0: first map_ram rejects overlap before registration.
        const syle::hv::phys_ext pre_low{UINT64_C(0x50000000), 4096u, nullptr};
        assert(guest6.memory()->map_ram(0, pre_low, 7, 6, false));
        assert(mmu6.maps == 1 && mmu6.unmaps == 0);

        syle::mach_cfg cfg6a{};
        cfg6a.vcpus = 1;
        cfg6a.ram_sz = 4096u;
        syle::machine m6a;
        assert(!m6a.build(cfg6a, mm6, dm6, arch6, guest6, 13));
        assert(!m6a.built() && !m6a.failed());
        assert(mmu6.unmaps == 0 && mm6.active_count(13) == 0 && !mm6.has_retained(13));
        assert(guest6.memory()->unmap(0));
        assert(mmu6.unmaps == 1);

        // 17b. Pre-existing region at high_ram_base: low_ram maps, high_ram rejects overlap.
        //      Rollback must unmap low_ram (GPA 0) but leave pre-existing high_ram intact.
        const uint64_t high_base = UINT64_C(0x100000);
        const syle::hv::phys_ext pre_high{UINT64_C(0x60000000), 4096u, nullptr};
        assert(guest6.memory()->map_ram(high_base, pre_high, 7, 6, false));
        const unsigned unmaps_before = mmu6.unmaps;

        syle::mach_cfg cfg6b{};
        cfg6b.vcpus = 1;
        cfg6b.ram_sz = UINT64_C(0x80000) + 4096u;
        cfg6b.mmio_base = UINT64_C(0x80000);
        cfg6b.mmio_sz = UINT64_C(0x80000);
        syle::machine m6b;
        assert(!m6b.build(cfg6b, mm6, dm6, arch6, guest6, 14));
        assert(!m6b.built() && !m6b.failed());
        assert(mmu6.unmaps == unmaps_before + 1);
        assert(mm6.active_count(14) == 0 && !mm6.has_retained(14));
        assert(guest6.memory()->unmap(high_base));
        assert(guest6.memory()->try_close());
        assert(guest6.unbind_memory());
    }

    // 18. Regression: machine::build() requires an exclusive, clean vm_id pool in memmgr/devmgr
    //     and rejects pre-existing active or retained grants BEFORE any side effects or reap.
    {
        syle::memmgr mm7;
        mock_mem_backend mb7{};
        assert(mm7.bind_backend(kMemOps, &mb7));
        syle::devmgr dm7;
        mock_dev_backend db7{};
        assert(dm7.bind_backend(kDevOps, &db7));
        const syle::dev_desc desc7{0x0900u, 0, 0x020000u, syle::dev_desc::kFlagDma};
        assert(dm7.reg(&desc7, 1));
        syle::hv arch7{};
        syle::vm guest7{};
        mock_mmu mmu7{};
        syle::hv::mmu stage2_7(&mmu7, &kMmuOps);
        int tok7 = 1;
        assert(guest7.bind_memory(stage2_7, &tok7));

        syle::mach_cfg cfg7{};
        cfg7.vcpus = 1;
        cfg7.ram_sz = 4096u;

        // 18a. Pre-existing active and retained memmgr grant on vm_id=15.
        syle::mem_grant pre_mg{};
        assert(mm7.alloc(15, 4096u, 0, pre_mg));
        syle::machine m7a;
        assert(!m7a.build(cfg7, mm7, dm7, arch7, guest7, 15));
        assert(!m7a.built() && !m7a.failed() && mb7.allocs == 1 && mb7.frees == 0 && mmu7.maps == 0);
        mb7.free_mode = syle::free_rc::retry;
        assert(!mm7.try_free(15, pre_mg));
        mb7.free_mode = syle::free_rc::ok;
        const unsigned frees_before = mb7.frees;
        assert(!m7a.build(cfg7, mm7, dm7, arch7, guest7, 15));
        assert(!m7a.built() && !m7a.failed() && mb7.allocs == 1 && mb7.frees == frees_before && mm7.has_retained(15));
        assert(mm7.reap(15) && !mm7.has_retained(15));

        // 18b. Pre-existing active and retained devmgr grant on vm_id=16.
        syle::pt_grant pre_pg{};
        assert(dm7.assign(16, 0x0900u, pre_pg));
        syle::machine m7b;
        assert(!m7b.build(cfg7, mm7, dm7, arch7, guest7, 16));
        assert(!m7b.built() && !m7b.failed() && mb7.allocs == 1 && db7.revokes == 0 && mmu7.maps == 0);
        db7.revoke_mode = syle::free_rc::retry;
        assert(!dm7.try_revoke(16, pre_pg));
        db7.revoke_mode = syle::free_rc::ok;
        const unsigned revokes_before = db7.revokes;
        assert(!m7b.build(cfg7, mm7, dm7, arch7, guest7, 16));
        assert(!m7b.built() && !m7b.failed() && db7.revokes == revokes_before && dm7.has_retained(16));
        assert(dm7.reap(16) && !dm7.has_retained(16));

        assert(guest7.memory()->try_close());
        assert(guest7.unbind_memory());
    }

    std::puts("vmm_mach: memmgr/devmgr policy & quarantine, 4-layer mach build/reset/DMA-first teardown PASS");
    return 0;
}
