#include <new>
#include <cassert>
#include <cstdio>
#include <cstdint>

#include "../hv/mmu.hpp"
#include "../hv/backend/l2_ctx.hpp"
#include "../hv/vmx/nested/nested_vmx.h"
#include "../vmm.hpp"
#include "../vmm/admit.hpp"
#include "../vmm/assembly.hpp"
#include "../vmm/quota.hpp"

constinit ::vmm::quota g_constinit_mm;
constinit ::vmm::admit g_constinit_dm;
constinit ::vmm::assembly_receipt g_constinit_receipt;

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
                    using vmm_t = syle::vmm;
                    ptr->~vmm_t();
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

    bool mock_alloc(void *raw, uint64_t vm_id, uint64_t sz, uint32_t, syle::hv_phys_ext &out) noexcept {
        assert(vm_id != 0u);
        auto &b = *static_cast<mock_mem_backend *>(raw);
        if (b.fail_alloc)
            return false;
        ++b.allocs;
        out = {b.next_hpa, sz, nullptr};
        b.next_hpa += sz;
        return true;
    }

    syle::free_rc mock_try_free(void *raw, uint64_t vm_id, const syle::hv_phys_ext &) noexcept {
        assert(vm_id != 0u);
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

    bool mock_dev_assign(void *raw, uint64_t, uint16_t, uint8_t, uint16_t &irqs_out) noexcept {
        auto &b = *static_cast<mock_dev_backend *>(raw);
        if (b.fail_assign)
            return false;
        ++b.assigns;
        irqs_out = b.assign_irqs;
        return true;
    }

    syle::free_rc mock_dev_revoke(void *raw, uint64_t, uint16_t, uint8_t) noexcept {
        auto &b = *static_cast<mock_dev_backend *>(raw);
        ++b.revokes;
        return b.revoke_mode;
    }

    constexpr syle::dev_backend_ops kDevOps{mock_dev_assign, mock_dev_revoke};

    struct mock_mmu {
            ::vmm::quota *policy_mm{};
            uint64_t policy_epoch{};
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

    syle::hv_mmu_rc mmu_map(void *raw, uint64_t gpa, uint64_t hpa, uint64_t sz, uint8_t perm, uint8_t mtype,
                            bool) noexcept {
        auto &m = *static_cast<mock_mmu *>(raw);
        if (m.policy_mm && !m.policy_mm->window_allows(m.policy_epoch, gpa, hpa, sz, perm, mtype))
            return syle::hv_mmu_rc::denied;
        if (m.fail_map_after && m.maps >= m.fail_map_after)
            return syle::hv_mmu_rc::fail;
        ++m.maps;
        return syle::hv_mmu_rc::ok;
    }

    bool mock_phys_write(void *raw, uint64_t, const void *src, size_t len) noexcept {
        if (raw)
            ++(*static_cast<unsigned *>(raw));
        return src != nullptr && len == 4096u;
    }

    syle::hv_mmu_rc mmu_unmap(void *raw, uint64_t, uint64_t) noexcept {
        ++static_cast<mock_mmu *>(raw)->unmaps;
        return syle::hv_mmu_rc::ok;
    }

    syle::hv_mmu_rc mmu_prot(void *, uint64_t, uint64_t, uint8_t) noexcept {
        return syle::hv_mmu_rc::ok;
    }

    syle::hv_mmu_rc mmu_retype(void *, uint64_t, uint64_t, uint8_t) noexcept {
        return syle::hv_mmu_rc::ok;
    }

    syle::hv_mmu_rc mmu_xlate(const void *, uint64_t, syle::hv_mmu_map &) noexcept {
        return syle::hv_mmu_rc::miss;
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

    constexpr syle::hv_mmu_ops kMmuOps{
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

    bool stop_gated_assign(void *, uint64_t, uint16_t, uint8_t, uint16_t &irqs_out) noexcept {
        irqs_out = 2u;
        return true;
    }

    syle::free_rc stop_gated_revoke(void *raw, uint64_t, uint16_t, uint8_t) noexcept {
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
                assert(b.reenter_vmm->assign_dev(1, 0x0700u, pg));
                b.reenter_db->revoke_mode = syle::free_rc::retry;
                assert(!b.reenter_vmm->try_revoke_dev(1, pg));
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
    assert(g_constinit_receipt.empty());

    // 2. vmm::quota: alloc, try_free, retry quarantine -> reap, locked quarantine.
    alignas(::vmm::quota) static std::byte mm_storage[sizeof(::vmm::quota)]{};
    auto &mm = *::new (mm_storage) ::vmm::quota{};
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

    // 3. vmm::admit: atomic registration, policy blocks host_reserved/boot, assign/revoke/quarantine/reap.
    ::vmm::admit dm;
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

    // 4. End-to-end 4-layer assembly: quota + admit + hv + machine -> vm (vmem + bus), reset,
    //    device-close & DMA-first reverse teardown with transient failure retry.
    ::vmm::quota mm2;
    mock_mem_backend mb2{};
    assert(mm2.bind_backend(kMemOps, &mb2));
    syle::hv arch{};
    syle::vm guest{};
    mock_mmu mmu_state{};
    mmu_state.policy_mm = &mm2;
    mmu_state.policy_epoch = mm2.open_space(7);
    assert(mmu_state.policy_epoch != 0u);
    syle::hv_mmu stage2(&mmu_state, &kMmuOps);
    int machine_token = 1;
    assert(guest.bind_memory(stage2, &machine_token));

    static const uint8_t fake_fw[4096]{};
    const uint16_t bdfs[1] = {0x0100u};
    unsigned fw_writes = 0;
    vmm::assembly_cfg cfg{};
    cfg.ram_sz = UINT64_C(0x300000);      // 3 MiB total
    cfg.mmio_base = UINT64_C(0x200000);   // 2 MiB Low RAM
    cfg.mmio_sz = UINT64_C(0x100000);     // 1 MiB MMIO hole -> 1 MiB High RAM at 0x300000
    cfg.fw_img = fake_fw;
    cfg.fw_sz = sizeof(fake_fw);
    cfg.phys_write = mock_phys_write;
    cfg.phys_write_ctx = &fw_writes;
    cfg.pci_pt = true;
    cfg.pt_bdfs = bdfs;
    cfg.pt_count = 1;

    vmm::assembly_receipt rec{};
    assert(vmm::vm_assembly::assemble(cfg, mm2, dm, guest, 7, rec));
    assert(!rec.empty() && fw_writes == 1u);
    assert(rec.low_ram_sz == UINT64_C(0x200000));
    assert(rec.high_ram_base == UINT64_C(0x300000) && rec.high_ram_sz == UINT64_C(0x100000));
    assert(rec.fw_gpa == UINT64_C(0xfffff000));
    assert(rec.pt_assigned_count() == 1 && dm.assigned_count(7) == 1 && mm2.active_count(7) == 3);
    assert(guest.memory()->ready());
    // Firmware stubs were wired onto vm::devs().
    uint64_t val = 0;
    assert(guest.devs().pio(0x92u, 1u, false, val) && val == 2u);
    assert(guest.devs().mmio(UINT64_C(0xfed40000), 1u, false, val) && val == 0xffu);

    // Warm reset syncs Stage-2 MMU.
    assert(vmm::vm_assembly::reset(guest) && mmu_state.syncs >= 1);

    // Reverse teardown: transient DMA revoke failure MUST block Stage-2 close & memory free.
    struct busy_vdev_ctx {
        bool allow_close{};
    } vdev_ctx{};
    constexpr syle::dev_ops kBusyVdevOps{
        .try_close = [](void *raw) noexcept -> bool { return static_cast<busy_vdev_ctx *>(raw)->allow_close; },
    };
    assert(guest.devs().register_device(&vdev_ctx, &kBusyVdevOps));
    db.revoke_mode = syle::free_rc::retry;
    const unsigned frees_before = mb2.frees;
    const unsigned closes_before = mmu_state.closes;
    assert(!vmm::vm_assembly::try_teardown(mm2, dm, guest, rec));
    assert(!rec.empty() && dm.has_retained(7) && mmu_state.closes == closes_before && mb2.frees == frees_before);

    // Once DMA revoke succeeds, non-owning virtual bus failure marks teardown failed and preserves
    // receipt retry state WITHOUT blocking independent Stage-2 close & host memory release.
    db.revoke_mode = syle::free_rc::ok;
    assert(!vmm::vm_assembly::try_teardown(mm2, dm, guest, rec));
    assert(!rec.empty() && rec.close_devs_on_teardown && !dm.has_retained(7) && !mm2.has_retained(7));
    assert(mm2.active_count(7) == 0 && mmu_state.closed && mb2.frees == frees_before + 3);

    // Once virtual device closes, retry completes teardown and clears receipt.
    vdev_ctx.allow_close = true;
    assert(vmm::vm_assembly::try_teardown(mm2, dm, guest, rec));
    assert(rec.empty() && !dm.has_retained(7) && !mm2.has_retained(7));
    assert(mm2.active_count(7) == 0 && mmu_state.closed && mb2.frees == frees_before + 3);
    assert(guest.unbind_memory());
    mm2.close_space(mmu_state.policy_epoch);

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
        assert(root.bind_mem_backend(kMemOps, &vmb));
        assert(root.bind_dev_backend(kDevOps, &vdb));
        const syle::dev_desc vdev = {0x0200u, 0, 0x020000u, syle::dev_desc::kFlagMsi | syle::dev_desc::kFlagDma};
        assert(root.register_pci_inventory(&vdev, 1));

        syle::mem_grant vg{};
        syle::pt_grant vpg{};
        assert(root.alloc_mem(1, 4096, 0, vg));
        assert(root.assign_dev(1, 0x0200u, vpg));

        // Quarantine both a memory grant and a DMA device; make memory backend ready to free
        // while DMA revoke is still retrying. vmm::disable() must NOT reap/free memory yet!
        vmb.free_mode = syle::free_rc::retry;
        assert(!root.try_free_mem(1, vg));
        vdb.revoke_mode = syle::free_rc::retry;
        assert(!root.try_revoke_dev(1, vpg));
        assert(root.has_retained_mem(1) && root.has_retained_devs(1));

        vmb.free_mode = syle::free_rc::ok;
        const unsigned mem_frees_before = vmb.frees;
        assert(root.disable() == -SYLE_GUEST_EQUARANTINED);
        assert(vmb.frees == mem_frees_before);
        assert(root.has_retained_mem(1) && root.has_retained_devs(1));

        // Once DMA revoke succeeds, vmm::disable() reaps admit first, then quota, and succeeds.
        vdb.revoke_mode = syle::free_rc::ok;
        assert(root.disable() == 0);
        assert(!root.has_retained_devs(1) && !root.has_retained_mem(1));
        assert(vmb.frees == mem_frees_before + 1);
        assert(root.shutdown() == 0);
    }

    // 6. Regression: all-zero pt_grant (bdf=0, gslot=0, irqs=0) must be tracked explicitly and revoked.
    {
        ::vmm::quota mm3;
        mock_mem_backend mb3{};
        assert(mm3.bind_backend(kMemOps, &mb3));
        ::vmm::admit dm3;
        mock_dev_backend db3{};
        db3.assign_irqs = 0u;
        assert(dm3.bind_backend(kDevOps, &db3));
        const syle::dev_desc zero_dev = {0x0000u, 0, 0x060000u, syle::dev_desc::kFlagMsi | syle::dev_desc::kFlagDma};
        assert(dm3.reg(&zero_dev, 1));

        syle::hv arch3{};
        syle::vm guest3{};
        mock_mmu mmu3{};
        mmu3.policy_mm = &mm3;
        mmu3.policy_epoch = mm3.open_space(9);
        assert(mmu3.policy_epoch != 0u);
        syle::hv_mmu stage2_3(&mmu3, &kMmuOps);
        int tok3 = 1;
        assert(guest3.bind_memory(stage2_3, &tok3));

        const uint16_t zero_bdf[1] = {0x0000u};
        vmm::assembly_cfg cfg3{};
        cfg3.ram_sz = UINT64_C(0x100000);
        cfg3.pci_pt = true;
        cfg3.pt_bdfs = zero_bdf;
        cfg3.pt_count = 1;

        vmm::assembly_receipt r3{};
        assert(vmm::vm_assembly::assemble(cfg3, mm3, dm3, guest3, 9, r3));
        assert(r3.pt_assigned_count() == 1 && dm3.assigned_count(9) == 1);

        // Revoke failure on all-zero grant must block Stage-2 close & memory free.
        db3.revoke_mode = syle::free_rc::retry;
        assert(!vmm::vm_assembly::try_teardown(mm3, dm3, guest3, r3));
        assert(!r3.empty() && dm3.has_retained(9) && !mmu3.closed && mb3.frees == 0);

        // Retry once revoke succeeds closes Stage-2 and frees memory.
        db3.revoke_mode = syle::free_rc::ok;
        assert(vmm::vm_assembly::try_teardown(mm3, dm3, guest3, r3));
        assert(r3.empty() && dm3.assigned_count(9) == 0 && !dm3.has_retained(9));
        assert(mmu3.closed && mb3.frees == 1);
        assert(guest3.unbind_memory());
        mm3.close_space(mmu3.policy_epoch);
    }

    // 7. Regression: rollback_partial() on build() failure must NOT wipe pre-existing bus routes,
    //    and must revoke quota windows before freeing memory on a policy-protected domain.
    {
        ::vmm::quota mm4;
        mock_mem_backend mb4{};
        assert(mm4.bind_backend(kMemOps, &mb4));
        ::vmm::admit dm4;
        mock_dev_backend db4{};
        assert(dm4.bind_backend(kDevOps, &db4));
        syle::hv arch4{};
        syle::vm guest4{};
        mock_mmu mmu4{};
        mmu4.policy_mm = &mm4;
        mmu4.policy_epoch = mm4.open_space(11);
        assert(mmu4.policy_epoch != 0u);
        syle::hv_mmu stage2_4(&mmu4, &kMmuOps);
        int tok4 = 1;
        assert(guest4.bind_memory(stage2_4, &tok4));

        // Pre-register a route on PIO 0x92 so register_firmware_stubs() conflicts and fails build().
        int pre_tok = 1;
        assert(guest4.devs().register_pio(0x92u, 1u, &pre_tok, &kPreexistingPioOps));

        vmm::assembly_cfg cfg4{};
        cfg4.ram_sz = UINT64_C(0x100000);

        vmm::assembly_receipt r4{};
        assert(!vmm::vm_assembly::assemble(cfg4, mm4, dm4, guest4, 11, r4));
        assert(r4.empty());
        assert(mm4.active_count(11) == 0 && !mm4.has_retained(11));

        // The pre-existing PIO route on 0x92 MUST still be intact!
        uint64_t pre_val = 0;
        assert(guest4.devs().pio(0x92u, 1u, false, pre_val) && pre_val == 0x5au);
        assert(guest4.devs().try_close_all());
        assert(guest4.memory()->try_close());
        assert(guest4.unbind_memory());
        mm4.close_space(mmu4.policy_epoch);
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
        assert(root.bind_mem_backend(kMemOps, &vmb));
        assert(root.bind_dev_backend(kDevOps, &vdb));
        const syle::dev_desc vdev = {0x0300u, 0, 0x020000u, syle::dev_desc::kFlagMsi | syle::dev_desc::kFlagDma};
        assert(root.register_pci_inventory(&vdev, 1));

        // 8a. CREATE blocked while a stale device is still retained on an EMPTY VM slot.
        syle::pt_grant stale{};
        assert(root.assign_dev(1, 0x0300u, stale));
        vdb.revoke_mode = syle::free_rc::retry;
        assert(!root.try_revoke_dev(1, stale));
        assert(root.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == -SYLE_GUEST_EQUARANTINED);
        assert(gb.prepares == 0);
        vdb.revoke_mode = syle::free_rc::ok;

        // 8b. Once device can reap, CREATE -> START succeeds.
        const int64_t h1 = root.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h1 > 0 && gb.prepares == 1 && gb.releases == 0);
        assert(root.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h1), 0) == 0 && gb.starts == 1);

        // Assign and quarantine device; DESTROY and REAP must return EQUARANTINED with 0 releases.
        syle::pt_grant gdev{};
        assert(root.assign_dev(1, 0x0300u, gdev));
        assert(root.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h1), 0) == -SYLE_GUEST_EQUARANTINED);
        assert(root.call(1, SYLE_GUEST_REAP, 0, 0) == -SYLE_GUEST_EQUARANTINED);
        assert(gb.releases == 0);

        vdb.revoke_mode = syle::free_rc::retry;
        assert(!root.try_revoke_dev(1, gdev));
        assert(root.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h1), 0) == -SYLE_GUEST_EQUARANTINED);
        assert(root.call(1, SYLE_GUEST_REAP, 0, 0) == -SYLE_GUEST_EQUARANTINED);
        assert(gb.releases == 0);

        // Once device revoke succeeds, DESTROY reaps device, calls backend.release once, and allows new CREATE.
        vdb.revoke_mode = syle::free_rc::ok;
        assert(root.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h1), 0) == 0);
        assert(gb.releases == 1 && !root.has_retained_devs(1) && root.assigned_dev_count(1) == 0);

        const int64_t h2 = root.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h2 > h1 && gb.prepares == 2);
        assert(root.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h2), 0) == 0 && gb.starts == 2);

        // 8c. On disable() path with retained device + ready-to-free memory:
        //     backend.release() MUST remain 1 (zero new calls) and quota MUST NOT reap.
        syle::mem_grant gmem{};
        syle::pt_grant gdev2{};
        assert(root.alloc_mem(1, 4096, 0, gmem));
        assert(root.assign_dev(1, 0x0300u, gdev2));
        vmb.free_mode = syle::free_rc::retry;
        assert(!root.try_free_mem(1, gmem));
        vdb.revoke_mode = syle::free_rc::retry;
        assert(!root.try_revoke_dev(1, gdev2));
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
        assert(root.bind_dev_backend(kDevOps, &vdb));
        const syle::dev_desc vdev = {0x0400u, 0, 0x020000u, syle::dev_desc::kFlagMsi | syle::dev_desc::kFlagDma};
        assert(root.register_pci_inventory(&vdev, 1));

        syle::pt_grant stale{};
        assert(root.assign_dev(1, 0x0400u, stale));
        vdb.revoke_mode = syle::free_rc::retry;
        assert(!root.try_revoke_dev(1, stale));
        const unsigned revokes_before = vdb.revokes;

        // Invalid profile while device is quarantined -> must return -EINVAL, not -EQUARANTINED.
        assert(root.call(1, SYLE_GUEST_CREATE, 0, UINT64_C(0xdeadbeef)) == -SYLE_GUEST_EINVAL);
        assert(vdb.revokes == revokes_before && gb.prepares == 0 && root.has_retained_devs(1));

        // Even when backend is ready to revoke, invalid CREATE must NOT reap/clear the device.
        vdb.revoke_mode = syle::free_rc::ok;
        assert(root.call(1, SYLE_GUEST_CREATE, 0, UINT64_C(0xdeadbeef)) == -SYLE_GUEST_EINVAL);
        assert(vdb.revokes == revokes_before && gb.prepares == 0 && root.has_retained_devs(1));

        assert(root.reap_devs(1) && !root.has_retained_devs(1));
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
        assert(root.bind_dev_backend(kStopGatedDevOps, &sdb));
        const syle::dev_desc vdev = {0x0500u, 0, 0x020000u, syle::dev_desc::kFlagMsi | syle::dev_desc::kFlagDma};
        assert(root.register_pci_inventory(&vdev, 1));

        const int64_t h1 = root.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h1 > 0);
        assert(root.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h1), 0) == 0);
        syle::pt_grant pg1{};
        assert(root.assign_dev(1, 0x0500u, pg1));
        // Initial revoke while guest is still running fails -> quarantined/retained.
        assert(!root.try_revoke_dev(1, pg1) && root.has_retained_devs(1) && sdb.revokes == 1);

        // disable() stops the running guest first (stops == 1), which allows stop-gated
        // device revocation to succeed on reap and then completes release().
        assert(root.disable() == 0);
        assert(gb.stops == 1 && sdb.revokes == 2 && gb.releases == 1);
        assert(!root.has_retained_devs(1) && root.assigned_dev_count(1) == 0);

        assert(root.shutdown() == 0);

        // Also verify DRAINING permits explicit STOP when a retained device keeps disable() quarantined.
        vmm_box root2_box(1);
        auto &root2 = *root2_box;
        counting_guest_backend gb2{};
        assert(root2.initialize(1, &kCountingBackend, &gb2, nullptr, nullptr));
        assert(root2.enable() == 0);
        mock_dev_backend vdb2{};
        assert(root2.bind_dev_backend(kDevOps, &vdb2));
        assert(root2.register_pci_inventory(&vdev, 1));
        const int64_t h2 = root2.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h2 > 0 && root2.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h2), 0) == 0);
        syle::pt_grant pg2{};
        assert(root2.assign_dev(1, 0x0500u, pg2));
        vdb2.revoke_mode = syle::free_rc::retry;
        assert(!root2.try_revoke_dev(1, pg2));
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
        assert(root.bind_dev_backend(kDevOps, &vdb));
        const syle::dev_desc vdev = {0x0600u, 0, 0x020000u, syle::dev_desc::kFlagMsi | syle::dev_desc::kFlagDma};
        assert(root.register_pci_inventory(&vdev, 1));

        const int64_t h1 = root.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h1 > 0 && root.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h1), 0) == 0);
        syle::pt_grant pg{};
        assert(root.assign_dev(1, 0x0600u, pg));
        vdb.revoke_mode = syle::free_rc::retry;
        assert(!root.try_revoke_dev(1, pg));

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
        assert(vdb.revokes == revokes0 + 1 && rsb.releases == 1 && !root.has_retained_devs(1));
        assert(root.shutdown() == 0);

        // Also verify direct disable() retry after transient stop failure (without explicit STOP).
        vmm_box root2_box(1);
        auto &root2 = *root2_box;
        retry_stop_backend rsb2{};
        assert(root2.initialize(1, &kRetryStopBackend, &rsb2, nullptr, nullptr));
        assert(root2.enable() == 0);
        mock_dev_backend vdb2{};
        assert(root2.bind_dev_backend(kDevOps, &vdb2));
        assert(root2.register_pci_inventory(&vdev, 1));
        const int64_t h2 = root2.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h2 > 0 && root2.call(1, SYLE_GUEST_START, static_cast<uint64_t>(h2), 0) == 0);
        syle::pt_grant pg2{};
        assert(root2.assign_dev(1, 0x0600u, pg2));
        vdb2.revoke_mode = syle::free_rc::retry;
        assert(!root2.try_revoke_dev(1, pg2));
        assert(root2.disable() == -SYLE_GUEST_EQUARANTINED && rsb2.stops == 1 && rsb2.releases == 0);
        rsb2.fail_stop = false;
        vdb2.revoke_mode = syle::free_rc::ok;
        assert(root2.disable() == 0);
        assert(rsb2.stops == 2 && vdb2.revokes == 2 && rsb2.releases == 1 && !root2.has_retained_devs(1));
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
        assert(root.bind_dev_backend(kDevOps, &vdb));
        const syle::dev_desc vdev = {0x0700u, 0, 0x020000u, syle::dev_desc::kFlagMsi | syle::dev_desc::kFlagDma};
        assert(root.register_pci_inventory(&vdev, 1));

        const int64_t h = root.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h > 0 && rsb.reenter_reap_rc == -SYLE_GUEST_EBUSY);
        assert(vdb.revokes == 1 && root.has_retained_devs(1));
        assert(root.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h), 0) == 0);
        assert(vdb.revokes == 2 && !root.has_retained_devs(1));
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
            [](void *, uint64_t, uint16_t, uint8_t, uint16_t &irqs) noexcept -> bool {
                irqs = 1;
                return true;
            },
            [](void *raw, uint64_t, uint16_t, uint8_t) noexcept -> syle::free_rc {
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
        const syle::dev_desc desc{0x0800u, 0, 0x020000u, syle::dev_desc::kFlagMsi | syle::dev_desc::kFlagDma};
        assert(root.bind_dev_backend(dev_ops, &rd));
        assert(root.register_pci_inventory(&desc, 1));
        syle::pt_grant grant{};
        assert(root.assign_dev(1, 0x0800u, grant));
        assert(!root.try_revoke_dev(1, grant));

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
            [](void *raw, uint64_t vm_id, uint64_t sz, uint32_t, syle::hv_phys_ext &out) noexcept -> bool {
                assert(vm_id != 0u);
                auto &b = *static_cast<discrete_mem_backend *>(raw);
                if (sz != 8192u)
                    return false;
                ++b.allocs;
                out = {0, sz, b.pages};
                return true;
            },
            [](void *raw, uint64_t vm_id, const syle::hv_phys_ext &) noexcept -> syle::free_rc {
                assert(vm_id != 0u);
                ++static_cast<discrete_mem_backend *>(raw)->frees;
                return syle::free_rc::ok;
            },
        };
        ::vmm::quota mm5;
        assert(mm5.bind_backend(discrete_ops, &dmb));
        ::vmm::admit dm5;
        mock_dev_backend db5{};
        assert(dm5.bind_backend(kDevOps, &db5));
        syle::hv arch5{};
        syle::vm guest5{};
        mock_mmu mmu5{};
        mmu5.policy_mm = &mm5;
        mmu5.policy_epoch = mm5.open_space(12);
        assert(mmu5.policy_epoch != 0u);
        mmu5.fail_map_after = 1;
        syle::hv_mmu stage2_5(&mmu5, &kMmuOps);
        int tok5 = 1;
        assert(guest5.bind_memory(stage2_5, &tok5));

        vmm::assembly_cfg cfg5{};
        cfg5.ram_sz = 8192u;

        vmm::assembly_receipt r5{};
        assert(!vmm::vm_assembly::assemble(cfg5, mm5, dm5, guest5, 12, r5));
        assert(!r5.empty());
        assert(mmu5.maps == 1 && dmb.allocs == 1 && dmb.frees == 0);
        assert(mm5.active_count(12) == 1 && !mmu5.closed);

        assert(vmm::vm_assembly::try_teardown(mm5, dm5, guest5, r5));
        assert(r5.empty() && mmu5.closed && dmb.frees == 1);
        assert(mm5.active_count(12) == 0 && !mm5.has_retained(12));
        assert(guest5.unbind_memory());
        mm5.close_space(mmu5.policy_epoch);
    }

    // 17. Regression: pre-existing overlapping vmem region rejected before registration
    //     must NOT be unmapped by machine::build() rollback_partial(), while any earlier
    //     region actually mapped by this build() IS unmapped and its backing is freed.
    {
        ::vmm::quota mm6;
        mock_mem_backend mb6{};
        assert(mm6.bind_backend(kMemOps, &mb6));
        ::vmm::admit dm6;
        mock_dev_backend db6{};
        assert(dm6.bind_backend(kDevOps, &db6));
        syle::hv arch6{};
        syle::vm guest6{};
        mock_mmu mmu6{};
        const uint64_t ep13 = mm6.open_space(13);
        const uint64_t ep14 = mm6.open_space(14);
        assert(ep13 != 0u && ep14 != 0u);
        syle::hv_mmu stage2_6(&mmu6, &kMmuOps);
        int tok6 = 1;
        assert(guest6.bind_memory(stage2_6, &tok6));

        // 17a. Pre-existing region at GPA 0: first map_ram rejects overlap before registration.
        const syle::hv_phys_ext pre_low{UINT64_C(0x50000000), 4096u, nullptr};
        assert(guest6.memory()->map_ram(0, pre_low, 7, 6, false));
        assert(mmu6.maps == 1 && mmu6.unmaps == 0);

        mmu6.policy_mm = &mm6;
        mmu6.policy_epoch = ep13;
        vmm::assembly_cfg cfg6a{};
        cfg6a.ram_sz = 4096u;
        vmm::assembly_receipt r6a{};
        assert(!vmm::vm_assembly::assemble(cfg6a, mm6, dm6, guest6, 13, r6a));
        assert(r6a.empty());
        assert(mmu6.unmaps == 0 && mm6.active_count(13) == 0 && !mm6.has_retained(13));
        assert(guest6.memory()->unmap(0));
        assert(mmu6.unmaps == 1);

        // 17b. Pre-existing region at high_ram_base: low_ram maps, high_ram rejects overlap.
        //      Rollback must unmap low_ram (GPA 0), revoke its window, and leave pre-existing high_ram intact.
        mmu6.policy_mm = nullptr;
        const uint64_t high_base = UINT64_C(0x100000);
        const syle::hv_phys_ext pre_high{UINT64_C(0x60000000), 4096u, nullptr};
        assert(guest6.memory()->map_ram(high_base, pre_high, 7, 6, false));
        const unsigned unmaps_before = mmu6.unmaps;

        mmu6.policy_mm = &mm6;
        mmu6.policy_epoch = ep14;
        vmm::assembly_cfg cfg6b{};
        cfg6b.ram_sz = UINT64_C(0x80000) + 4096u;
        cfg6b.mmio_base = UINT64_C(0x80000);
        cfg6b.mmio_sz = UINT64_C(0x80000);
        vmm::assembly_receipt r6b{};
        assert(!vmm::vm_assembly::assemble(cfg6b, mm6, dm6, guest6, 14, r6b));
        assert(r6b.empty());
        assert(mmu6.unmaps == unmaps_before + 1);
        assert(mm6.active_count(14) == 0 && !mm6.has_retained(14));
        assert(guest6.memory()->unmap(high_base));
        assert(guest6.memory()->try_close());
        assert(guest6.unbind_memory());
        mm6.close_space(ep14);
        mm6.close_space(ep13);
    }

    // 18. Regression: machine::build() requires an exclusive, clean vm_id pool in memmgr/devmgr
    //     and rejects pre-existing active or retained grants BEFORE any side effects or reap.
    {
        ::vmm::quota mm7;
        mock_mem_backend mb7{};
        assert(mm7.bind_backend(kMemOps, &mb7));
        ::vmm::admit dm7;
        mock_dev_backend db7{};
        assert(dm7.bind_backend(kDevOps, &db7));
        const syle::dev_desc desc7{0x0900u, 0, 0x020000u, syle::dev_desc::kFlagMsi | syle::dev_desc::kFlagDma};
        assert(dm7.reg(&desc7, 1));
        syle::hv arch7{};
        syle::vm guest7{};
        mock_mmu mmu7{};
        syle::hv_mmu stage2_7(&mmu7, &kMmuOps);
        int tok7 = 1;
        assert(guest7.bind_memory(stage2_7, &tok7));

        vmm::assembly_cfg cfg7{};
        cfg7.ram_sz = 4096u;

        // 18a. Pre-existing active and retained memmgr grant on vm_id=15.
        syle::mem_grant pre_mg{};
        assert(mm7.alloc(15, 4096u, 0, pre_mg));
        vmm::assembly_receipt r7a{};
        assert(!vmm::vm_assembly::assemble(cfg7, mm7, dm7, guest7, 15, r7a));
        assert(r7a.empty() && mb7.allocs == 1 && mb7.frees == 0 && mmu7.maps == 0);
        mb7.free_mode = syle::free_rc::retry;
        assert(!mm7.try_free(15, pre_mg));
        mb7.free_mode = syle::free_rc::ok;
        const unsigned frees_before = mb7.frees;
        assert(!vmm::vm_assembly::assemble(cfg7, mm7, dm7, guest7, 15, r7a));
        assert(r7a.empty() && mb7.allocs == 1 && mb7.frees == frees_before && mm7.has_retained(15));
        assert(mm7.reap(15) && !mm7.has_retained(15));

        // 18b. Pre-existing active and retained devmgr grant on vm_id=16.
        syle::pt_grant pre_pg{};
        assert(dm7.assign(16, 0x0900u, pre_pg));
        vmm::assembly_receipt r7b{};
        assert(!vmm::vm_assembly::assemble(cfg7, mm7, dm7, guest7, 16, r7b));
        assert(r7b.empty() && mb7.allocs == 1 && db7.revokes == 0 && mmu7.maps == 0);
        db7.revoke_mode = syle::free_rc::retry;
        assert(!dm7.try_revoke(16, pre_pg));
        db7.revoke_mode = syle::free_rc::ok;
        const unsigned revokes_before = db7.revokes;
        assert(!vmm::vm_assembly::assemble(cfg7, mm7, dm7, guest7, 16, r7b));
        assert(r7b.empty() && db7.revokes == revokes_before && dm7.has_retained(16));
        assert(dm7.reap(16) && !dm7.has_retained(16));

        assert(guest7.memory()->try_close());
        assert(guest7.unbind_memory());
    }

    // 19. Production vmm::mgr QUARANTINED STOP retry, vm::create_cpu/tick_timers/destroy_cpu, and restored VM IRQ/PIC/event state machines.
    {
        vmm_box stop_box(1);
        auto &sm = *stop_box;
        struct stop_ctx {
            bool fail_stop{};
            unsigned stops{};
        } sctx{};
        const guest_backend sbe{
            [](void *, uint64_t) -> int { return 0; },
            [](void *) -> int { return 0; },
            [](void *raw) -> int {
                auto &c = *static_cast<stop_ctx *>(raw);
                ++c.stops;
                return c.fail_stop ? 1 : 0;
            },
            [](void *) -> int { return 0; },
            nullptr,
            nullptr,
            nullptr,
        };
        assert(sm.initialize(1, &sbe, &sctx, nullptr, nullptr));
        assert(sm.enable() == 0);
        const int64_t sh = sm.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(sh > 0 && sm.call(1, SYLE_GUEST_START, static_cast<uint64_t>(sh), 0) == 0);
        sctx.fail_stop = true;
        assert(sm.call(1, SYLE_GUEST_STOP, static_cast<uint64_t>(sh), 0) == -SYLE_GUEST_EQUARANTINED);
        assert(sm.state() == SYLE_GUEST_QUARANTINED);
        sctx.fail_stop = false;
        assert(sm.call(1, SYLE_GUEST_STOP, static_cast<uint64_t>(sh), 0) == 0);
        assert(sm.state() == SYLE_GUEST_STOPPED && sctx.stops == 2);
        assert(sm.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(sh), 0) == 0);
        assert(sm.shutdown() == 0);

        struct dummy_hvcpu final : syle::vp {};

        syle::vm gvm;
        dummy_hvcpu hw0;
        auto *c0 = gvm.create_cpu(0u, hw0);
        assert(c0 && gvm.cpu(0u) == c0 && c0->apic() == gvm.irq().lapic(0u));
        assert(gvm.create_cpu(0u, hw0) == nullptr);
        c0->timer().set_vec(0x45u); c0->timer().set_masked(false); c0->timer().arm_once(1000u);
        gvm.tick_timers(500u);
        uint8_t vec = 0;
        assert(!gvm.irq().next_irq(0u, vec));
        gvm.tick_timers(1000u);
        assert(gvm.irq().next_irq(0u, vec) && vec == 0x45u);
        // Verify first SYLE_GUEST_START accepts a freshly created idle vCPU, and restart after STOP also succeeds.
        {
            static int s_starts = 0;
            static int s_stops = 0;
            s_starts = 0;
            s_stops = 0;
            guest_backend gb{};
            gb.prepare = [](void *, uint64_t) -> int { return 0; };
            gb.start = [](void *) -> int { ++s_starts; return 0; };
            gb.stop = [](void *) -> int { ++s_stops; return 0; };
            gb.release = [](void *) -> int { return 0; };
            hv_instance_resources hr{};
            hr.acquire = [](void *) -> int { return 0; };
            hr.release = [](void *) -> int { return 0; };
            vmm_box vbox(2u);
            assert(vbox.ptr->initialize(1u, &gb, nullptr, &hr, nullptr));
            assert(vbox.ptr->enable() == 0);
            auto *vc0 = vbox.ptr->create_cpu(0u, hw0);
            assert(vc0 && vc0->quiescent() && !vc0->stopped());
            const int64_t h = vbox.ptr->call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
            assert(h > 0);
            assert(vbox.ptr->call(1u, SYLE_GUEST_START, static_cast<uint64_t>(h), 0u) == 0 && s_starts == 1);
            assert(vbox.ptr->call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(h), 0u) == 0 && s_stops == 1);
            assert(vbox.ptr->call(1u, SYLE_GUEST_START, static_cast<uint64_t>(h), 0u) == 0 && s_starts == 2);
            assert(vbox.ptr->call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(h), 0u) == 0 && s_stops == 2);
            assert(vbox.ptr->call(1u, SYLE_GUEST_REAP, 0u, 0u) == 0);
            assert(vbox.ptr->destroy_cpu(0u) && vbox.ptr->cpu(0u) == nullptr);
            assert(vbox.ptr->shutdown() == 0);
        }
        assert(gvm.destroy_cpu(0u) && gvm.cpu(0u) == nullptr && !gvm.irq().has_cpu(0u));
    }

    // 20. Production vcpu::step_once / vm::step_cpu / vmm::step_cpu execution loop (timer -> vlapic -> inject_event -> run -> bus::pio).
    {
        struct stepping_hvcpu final : syle::vp {
            syle::hv_gprs regs{};
            syle::hv_exit next_exit{};
            syle::hv_event last_event{};
            unsigned inject_count{};
            unsigned run_count{};
            int32_t bound{-1};

            bool has_typed_backend() const noexcept override { return true; }
            syle::hv_status bind_pcpu(uint32_t p) noexcept override { bound = static_cast<int32_t>(p); return syle::hv_status::ok; }
            int32_t bound_pcpu() const noexcept override { return bound; }
            syle::hv_status get_regs(syle::hv_gprs &out) const noexcept override { out = regs; return syle::hv_status::ok; }
            syle::hv_status set_regs(const syle::hv_gprs &in) noexcept override { regs = in; return syle::hv_status::ok; }
            syle::hv_status inject_event(const syle::hv_event &ev) noexcept override {
                last_event = ev;
                ++inject_count;
                return syle::hv_status::ok;
            }
            syle::hv_status run(syle::hv_exit &out) noexcept override {
                ++run_count;
                out = next_exit;
                return syle::hv_status::ok;
            }
        };

        struct pio_probe {
            uint64_t last_written{};
            unsigned writes{};
            unsigned reads{};
        } probe{};

        syle::dev_ops pio_ops{};
        pio_ops.pio = [](void *ctx, uint16_t port, uint8_t width, bool write, uint64_t &val) noexcept -> bool {
            auto &p = *static_cast<pio_probe *>(ctx);
            if (port != 0x3f8u || width != 1u)
                return false;
            if (write) {
                p.last_written = val & 0xffu;
                ++p.writes;
            } else {
                val = 0x5au;
                ++p.reads;
            }
            return true;
        };

        syle::vm gvm;
        assert(gvm.devs().register_pio(0x3f8u, 1u, &probe, &pio_ops));
        uint64_t fake_now = 0u;
        auto sample = [](void *ctx, uint64_t &out_ns, uint64_t &out_epoch) noexcept -> bool {
            out_ns = *static_cast<uint64_t *>(ctx);
            out_epoch = 1u;
            return true;
        };
        assert(gvm.clock().bind(sample, &fake_now) && gvm.clock().start());
        fake_now = 500u;

        stepping_hvcpu shw;
        shw.regs.rip = 0x1000u;
        shw.regs.rax = 0x41u;
        shw.regs.rflags = 0x202u;
        auto *sc0 = gvm.create_cpu(0u, shw);
        assert(sc0 != nullptr);
        sc0->timer().set_vec(0x45u);
        sc0->timer().set_masked(false);
        sc0->timer().arm_once(1000u);

        // Step 1 (t=500): timer not expired -> no IRQ, OUT 0x3f8 1-byte dispatched to bus::pio, RIP advances.
        shw.next_exit = {};
        shw.next_exit.reason = syle::exit_reason::io;
        shw.next_exit.qual = (UINT64_C(0x3f8) << 16) | 0u; /* 1-byte OUT */
        shw.next_exit.insn_len = 2u;
        syle::hv_exit ex{};
        assert(gvm.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(shw.inject_count == 0 && shw.run_count == 1);
        assert(probe.writes == 1 && probe.last_written == 0x41u && shw.regs.rip == 0x1002u);

        // Step 2 (t=1000): timer expires -> vlapic -> inject_event(0x45), IN 0x3f8 updates AL=0x5a, RIP advances.
        fake_now = 1000u;
        shw.next_exit.qual = (UINT64_C(0x3f8) << 16) | 8u; /* 1-byte IN */
        shw.next_exit.insn_len = 1u;
        assert(gvm.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(shw.inject_count == 1 && shw.last_event.vector == 0x45u && shw.run_count == 2);
        assert(probe.reads == 1 && (shw.regs.rax & 0xffu) == 0x5au && shw.regs.rip == 0x1003u);

        // Step 3: HLT -> exit_act::halt, subsequent step while halted does not enter run() until timer/IRQ wakes it.
        shw.next_exit.reason = syle::exit_reason::hlt;
        shw.next_exit.insn_len = 1u;
        assert(gvm.step_cpu(0u, 0u, ex) == syle::exit_act::halt);
        assert(shw.regs.rip == 0x1004u && shw.run_count == 3);
        assert(gvm.step_cpu(0u, 0u, ex) == syle::exit_act::halt);
        assert(shw.run_count == 3);

        // Step 4: Guest EOI retires 0x45, then timer wakes halted vCPU and triple_fault returns exit_act::stop.
        gvm.irq().lapic(0u)->eoi();
        sc0->timer().arm_once(2000u);
        fake_now = 2000u;
        shw.next_exit.reason = syle::exit_reason::triple_fault;
        assert(gvm.step_cpu(0u, 0u, ex) == syle::exit_act::stop);
        assert(shw.inject_count == 2 && shw.run_count == 4);

        assert(gvm.destroy_cpu(0u));
        assert(gvm.devs().try_close_all());
    }

    // 21. v6 regressions: CPUID/MSR exit handling + timer MSR arming, vmm::disable()/shutdown()
    //     destroying a live vCPU during HV_INSTANCE_DRAINING, and umach console ring callbacks.
    {
        struct msr_hvcpu final : syle::vp {
            syle::hv_gprs regs{};
            syle::hv_sregs sregs{};
            syle::hv_exit next_exit{};
            syle::hv_event last_event{};
            unsigned inject_count{};
            int32_t bound{-1};

            bool has_typed_backend() const noexcept override { return true; }
            syle::hv_status bind_pcpu(uint32_t p) noexcept override { bound = static_cast<int32_t>(p); return syle::hv_status::ok; }
            int32_t bound_pcpu() const noexcept override { return bound; }
            syle::hv_status get_regs(syle::hv_gprs &out) const noexcept override { out = regs; return syle::hv_status::ok; }
            syle::hv_status set_regs(const syle::hv_gprs &in) noexcept override { regs = in; return syle::hv_status::ok; }
            syle::hv_status get_sregs(syle::hv_sregs &out) const noexcept override { out = sregs; return syle::hv_status::ok; }
            syle::hv_status set_sregs(const syle::hv_sregs &in) noexcept override { sregs = in; return syle::hv_status::ok; }
            syle::hv_status inject_event(const syle::hv_event &ev) noexcept override {
                last_event = ev;
                ++inject_count;
                return syle::hv_status::ok;
            }
            syle::hv_status run(syle::hv_exit &out) noexcept override {
                out = next_exit;
                return syle::hv_status::ok;
            }
        };

        // 21a. CPUID + MSR read/write (LVT_TIMER + IA32_TSC_DEADLINE + EOI) in vcpu::step_once.
        syle::vm vm21;
        uint64_t now21 = 0u;
        auto clk21 = [](void *ctx, uint64_t &out_ns, uint64_t &out_epoch) noexcept -> bool {
            out_ns = *static_cast<uint64_t *>(ctx);
            out_epoch = 1u;
            return true;
        };
        assert(vm21.clock().bind(clk21, &now21) && vm21.clock().start());
        msr_hvcpu hw21;
        hw21.regs.rip = 0x2000u;
        hw21.regs.rax = 0x40000000u;
        assert(vm21.create_cpu(0u, hw21) != nullptr);

        syle::hv_exit ex{};
        hw21.next_exit = {};
        hw21.next_exit.reason = syle::exit_reason::cpuid;
        hw21.next_exit.insn_len = 2u;
        assert(vm21.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(hw21.regs.rip == 0x2002u && hw21.regs.rax == 0x40000000u && hw21.regs.rbx == 0x656c7953u);

        // Configure X2APIC LVT_TIMER (MSR 0x832) unmasked with vector 0x52.
        hw21.regs.rcx = 0x832u;
        hw21.regs.rax = 0x52u;
        hw21.regs.rdx = 0u;
        hw21.next_exit.reason = syle::exit_reason::msr_write;
        assert(vm21.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(hw21.regs.rip == 0x2004u);

        // Arm IA32_TSC_DEADLINE (MSR 0x6e0) at 1000 TSC ticks (= 500ns at 2.0 GHz default).
        hw21.regs.rcx = 0x6e0u;
        hw21.regs.rax = 1000u;
        hw21.regs.rdx = 0u;
        assert(vm21.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(hw21.regs.rip == 0x2006u);
        assert(vm21.cpu(0u)->timer().deadline_ns() == 500u);

        // Read back IA32_TSC_DEADLINE via msr_read (must return TSC ticks, not ns).
        hw21.regs.rcx = 0x6e0u;
        hw21.regs.rax = 0u;
        hw21.regs.rdx = 0u;
        hw21.next_exit.reason = syle::exit_reason::msr_read;
        assert(vm21.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(hw21.regs.rip == 0x2008u && hw21.regs.rax == 1000u && hw21.regs.rdx == 0u);

        // Advance clock to 500ns -> timer fires and injects vector 0x52, then EOI via MSR 0x80b.
        now21 = 500u;
        hw21.regs.rflags = 0x202u;
        hw21.regs.rcx = 0x80bu;
        hw21.regs.rax = 0u;
        hw21.regs.rdx = 0u;
        hw21.next_exit.reason = syle::exit_reason::msr_write;
        assert(vm21.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(hw21.inject_count == 1 && hw21.last_event.vector == 0x52u && hw21.regs.rip == 0x200au);

        // 21a-non-nested: ext_irq must NOT mutate CF/RIP; exception must fail-closed without mutating CF/RIP.
        hw21.regs.rflags = 0x2u;
        hw21.next_exit = {};
        hw21.next_exit.reason = syle::exit_reason::ext_irq;
        hw21.next_exit.insn_len = 3u;
        assert(vm21.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(hw21.regs.rip == 0x200au && hw21.regs.rflags == 0x2u);

        hw21.next_exit.reason = syle::exit_reason::exception;
        assert(vm21.step_cpu(0u, 0u, ex) == syle::exit_act::fault);
        assert(hw21.regs.rip == 0x200au && hw21.regs.rflags == 0x2u);

        // 21a-nested: Nested VMX exit advances RIP and sets CF=1 (VMfailInvalid) without affecting other exits.
        hw21.next_exit.reason = syle::exit_reason::nested;
        hw21.next_exit.insn_len = 3u;
        assert(vm21.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(hw21.regs.rip == 0x200du && (hw21.regs.rflags & 1u) == 1u);

        // 21a-tmr: X2APIC TMR_INIT overflow-safe arming clamps cleanly instead of wrapping.
        hw21.regs.rcx = 0x838u;
        hw21.regs.rax = UINT32_MAX;
        hw21.regs.rdx = UINT32_MAX;
        hw21.next_exit.reason = syle::exit_reason::msr_write;
        hw21.next_exit.insn_len = 2u;
        assert(vm21.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(hw21.regs.rip == 0x200fu);
        assert(vm21.cpu(0u)->timer().armed() && vm21.cpu(0u)->timer().deadline_ns() == UINT64_MAX);

        // 21a-sipi: BSP INIT + SIPI via X2APIC ICR (MSR 0x830) wakes AP 1 and sets CS/RIP.
        msr_hvcpu hw21_ap;
        auto *ap21 = vm21.create_cpu(1u, hw21_ap);
        assert(ap21 != nullptr && ap21->init(1u, syle::cpu_role::ap) && ap21->halted());
        hw21.regs.rcx = 0x830u;
        hw21.regs.rdx = 1u;          /* dest AP 1 */
        hw21.regs.rax = (5u << 8);   /* INIT */
        hw21.next_exit.reason = syle::exit_reason::msr_write;
        hw21.next_exit.insn_len = 2u;
        assert(vm21.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(ap21->halted());
        hw21.regs.rax = (6u << 8) | 0x08u; /* SIPI vector 0x08 */
        assert(vm21.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(!ap21->halted() && hw21_ap.sregs.cs.base == 0x8000u && hw21_ap.sregs.cs.selector == 0x0800u &&
               hw21_ap.regs.rip == 0u);
        assert(vm21.destroy_cpu(1u));
        assert(vm21.destroy_cpu(0u));

        // 21b. vmm::disable() / shutdown() must allow backend.release -> destroy_cpu(0) during DRAINING.
        struct drain_ctx {
            syle::vmm *root{};
            msr_hvcpu *hw{};
            bool created{};
            bool destroyed{};
        } dctx{};
        syle::vmm vmm21(1u);
        dctx.root = &vmm21;
        dctx.hw = &hw21;
        const ::guest_backend drain_be{
            [](void *raw, uint64_t) -> int {
                auto &c = *static_cast<drain_ctx *>(raw);
                if (!c.root->create_cpu(0u, *c.hw))
                    return 1;
                c.created = true;
                return 0;
            },
            [](void *) -> int { return 0; },
            [](void *) -> int { return 0; },
            [](void *raw) -> int {
                auto &c = *static_cast<drain_ctx *>(raw);
                if (c.created) {
                    if (!c.root->destroy_cpu(0u))
                        return 1;
                    c.created = false;
                    c.destroyed = true;
                }
                return 0;
            },
            nullptr,
            nullptr,
            nullptr,
        };
        const ::hv_instance_resources drain_res{
            [](void *) -> int { return 0; },
            [](void *) -> int { return 0; },
        };
        assert(vmm21.initialize(1u, &drain_be, &dctx, &drain_res, &dctx));
        assert(vmm21.enable() == 0);
        const int64_t h21 = vmm21.call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
        assert(h21 > 0 && dctx.created && vmm21.cpu(0u) != nullptr);
        assert(vmm21.disable() == 0);
        assert(dctx.destroyed && !dctx.created && vmm21.cpu(0u) == nullptr);
        assert(vmm21.shutdown() == 0);
    }

    // 22. v10 regressions: CPUID leaf 1 feature honesty (no false VMX), tsc_origin + vclock pause offset,
    //     virq::has_pending, and atomic SIPI rollback + fault latch on rollback failure.
    {
        struct rollback_hvcpu final : syle::vp {
            syle::hv_gprs regs{};
            syle::hv_sregs sregs{};
            syle::hv_exit next_exit{};
            int32_t bound{-1};
            bool fail_set_regs{false};
            unsigned set_sregs_calls{0};
            unsigned fail_set_sregs_on_call{0};

            bool has_typed_backend() const noexcept override { return true; }
            syle::hv_status bind_pcpu(uint32_t p) noexcept override { bound = static_cast<int32_t>(p); return syle::hv_status::ok; }
            int32_t bound_pcpu() const noexcept override { return bound; }
            syle::hv_status get_regs(syle::hv_gprs &out) const noexcept override { out = regs; return syle::hv_status::ok; }
            syle::hv_status set_regs(const syle::hv_gprs &in) noexcept override {
                if (fail_set_regs)
                    return syle::hv_status::hw_fault;
                regs = in;
                return syle::hv_status::ok;
            }
            syle::hv_status get_sregs(syle::hv_sregs &out) const noexcept override { out = sregs; return syle::hv_status::ok; }
            syle::hv_status set_sregs(const syle::hv_sregs &in) noexcept override {
                ++set_sregs_calls;
                if (fail_set_sregs_on_call && set_sregs_calls == fail_set_sregs_on_call)
                    return syle::hv_status::hw_fault;
                sregs = in;
                return syle::hv_status::ok;
            }
            syle::hv_status inject_event(const syle::hv_event &) noexcept override { return syle::hv_status::ok; }
            syle::hv_status run(syle::hv_exit &out) noexcept override {
                out = next_exit;
                return syle::hv_status::ok;
            }
        };

        syle::vm vm22;
        uint64_t now22 = 1000u; /* Non-zero host clock origin at VM start */
        auto clk22 = [](void *ctx, uint64_t &out_ns, uint64_t &out_epoch) noexcept -> bool {
            out_ns = *static_cast<uint64_t *>(ctx);
            out_epoch = 1u;
            return true;
        };
        assert(vm22.clock().bind(clk22, &now22) && vm22.clock().start());
        /* Simulate a 500ns pause -> clock.offset_ns() == 1500ns */
        assert(vm22.clock().pause());
        now22 = 1500u;
        assert(vm22.clock().resume());
        assert(vm22.clock().offset_ns() == 1500u);

        rollback_hvcpu bsp_hw, ap_hw, ap2_hw;
        bsp_hw.regs.rip = 0x3000u;
        auto *bsp = vm22.create_cpu(0u, bsp_hw);
        auto *ap = vm22.create_cpu(1u, ap_hw);
        auto *ap2 = vm22.create_cpu(2u, ap2_hw);
        assert(bsp && ap && ap2);
        assert(ap->init(1u, syle::cpu_role::ap) && ap->waiting_sipi() && ap->halted());
        assert(ap2->init(2u, syle::cpu_role::ap) && ap2->waiting_sipi() && ap2->halted());

        // 22a. CPUID leaf 1 advertises Hypervisor and never falsely claims VMX.
        syle::hv_exit ex{};
        bsp_hw.regs.rax = 1u;
        bsp_hw.next_exit = {};
        bsp_hw.next_exit.reason = syle::exit_reason::cpuid;
        bsp_hw.next_exit.insn_len = 2u;
        assert(vm22.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        const uint32_t expected_base_ecx = (1u << 31);
        assert((bsp_hw.regs.rcx & expected_base_ecx) == expected_base_ecx);
        assert((bsp_hw.regs.rcx & (1u << 5)) == 0u);

        // 22b. tsc_origin + vclock start/pause offset aligns IA32_TSC_DEADLINE (MSR 0x6e0) to guest virtual time.
        bsp->set_tsc_origin(10000u);
        bsp_hw.regs.rcx = 0x832u;
        bsp_hw.regs.rax = 0x61u;
        bsp_hw.regs.rdx = 0u;
        bsp_hw.next_exit.reason = syle::exit_reason::msr_write;
        assert(vm22.step_cpu(0u, 0u, ex) == syle::exit_act::cont);

        /* +4000 TSC ticks above origin = 2000ns host time -> minus 1500ns clock offset = 500ns virtual time */
        bsp_hw.regs.rcx = 0x6e0u;
        bsp_hw.regs.rax = 14000u;
        bsp_hw.regs.rdx = 0u;
        assert(vm22.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(bsp->timer().deadline_ns() == 500u);

        // 22c. virq::has_pending reflects pending timer IRQ without consuming it.
        assert(!vm22.irq().has_pending(0u));
        now22 = 2000u; /* virtual now = 2000 - 1500 = 500ns */
        uint64_t vnow22 = 0u;
        assert(vm22.clock().now_ns(vnow22) && vnow22 == 500u);
        vm22.tick_timers(vnow22);
        assert(vm22.irq().has_pending(0u));
        uint8_t vec22 = 0u;
        assert(vm22.irq().next_irq(0u, vec22) && vec22 == 0x61u);
        assert(!vm22.irq().has_pending(0u));

        // 22d. Atomic SIPI rollback: if set_regs fails, sregs.cs is restored and AP stays waiting_sipi().
        ap_hw.sregs.cs = {0x12340u, 0xffffu, 0x1234u, 0x009bu};
        ap_hw.regs.rip = 0x7777u;
        ap_hw.fail_set_regs = true;
        bsp_hw.regs.rcx = 0x830u;
        bsp_hw.regs.rdx = 1u;
        bsp_hw.regs.rax = (6u << 8) | 0x09u; /* SIPI vector 0x09 */
        bsp_hw.next_exit.reason = syle::exit_reason::msr_write;
        assert(vm22.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(!ap->faulted() && ap->waiting_sipi() && ap->halted());
        assert(ap_hw.sregs.cs.base == 0x12340u && ap_hw.sregs.cs.selector == 0x1234u && ap_hw.regs.rip == 0x7777u);

        // Once set_regs succeeds, SIPI commits cleanly.
        ap_hw.fail_set_regs = false;
        assert(vm22.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(!ap->faulted() && !ap->waiting_sipi() && !ap->halted());
        assert(ap_hw.sregs.cs.base == 0x9000u && ap_hw.sregs.cs.selector == 0x0900u && ap_hw.regs.rip == 0u);

        // 22e. SIPI double-failure: set_regs fails AND rollback set_sregs fails -> latches faulted() and blocks step_cpu.
        ap2_hw.fail_set_regs = true;
        ap2_hw.fail_set_sregs_on_call = 2u; /* 1st call writes next_sregs, 2nd call rollback fails */
        bsp_hw.regs.rcx = 0x830u;
        bsp_hw.regs.rdx = 2u;
        bsp_hw.regs.rax = (6u << 8) | 0x0au;
        assert(vm22.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(ap2->faulted());
        assert(vm22.step_cpu(2u, 0u, ex) == syle::exit_act::fault);

        assert(vm22.destroy_cpu(2u));
        assert(vm22.destroy_cpu(1u));
        assert(vm22.destroy_cpu(0u));
    }

    // 23. Nested VMX real nvmx_init/VMXON/VMCLEAR/VMPTRLD/VMWRITE/VMLAUNCH -> enter_nested_l2 -> L2 exit reflection.
    {
        struct nested_hvcpu final : syle::vp {
            syle::hv_gprs regs{};
            syle::hv_exit next_exit{};
            bool l2_active{};
            uint64_t last_l1_gpa{};
            uint64_t last_l2_pa{};
            uint64_t last_synced_l2_rip{};
            unsigned sync_l2_calls{};
            unsigned enter_l2_calls{};
            unsigned drain_l2_calls{};
            syle::hv_status sync_nested_l2_vmcs_ctx(uint64_t l2_pa,
                                                    const syle::hv_nested_l2_ctx &l2_ctx) noexcept override {
                ++sync_l2_calls;
                last_l2_pa = l2_pa;
                last_synced_l2_rip = l2_ctx.gprs.rip;
                return syle::hv_status::ok;
            }

            bool has_typed_backend() const noexcept override { return true; }
            syle::hv_status bind_pcpu(uint32_t) noexcept override { return syle::hv_status::ok; }
            int32_t bound_pcpu() const noexcept override { return 0; }
            syle::hv_status get_regs(syle::hv_gprs &out) const noexcept override { out = regs; return syle::hv_status::ok; }
            syle::hv_status set_regs(const syle::hv_gprs &in) noexcept override { regs = in; return syle::hv_status::ok; }
            syle::hv_status run(syle::hv_exit &out) noexcept override { out = next_exit; return syle::hv_status::ok; }
            syle::hv_status enter_nested_l2(uint64_t l1_gpa, uint64_t l2_pa, bool, uint64_t) noexcept override {
                l2_active = true;
                last_l1_gpa = l1_gpa;
                last_l2_pa = l2_pa;
                ++enter_l2_calls;
                return syle::hv_status::ok;
            }
            syle::hv_status drain_nested_l2() noexcept override {
                l2_active = false;
                ++drain_l2_calls;
                return syle::hv_status::ok;
            }
            bool nested_l2_active() const noexcept override { return l2_active; }
        };

        struct real_nested_ctx {
            struct nvmx vmcs{};
            bool initialized{};
            unsigned l1_exits{};
            unsigned l2_exits{};
            unsigned msr_reads{};
        } nctx{};

        auto nested_exit_fn = [](void *raw, syle::vcpu &vc, const syle::hv_exit &ex) noexcept -> syle::exit_act {
            auto *c = static_cast<real_nested_ctx *>(raw);
            if (vc.hw()->nested_l2_active()) {
                ++c->l2_exits;
                assert(nvmx_exit_store(&c->vmcs, 0x4402u, ex.raw_reason));
                assert(nvmx_exit_store(&c->vmcs, 0x6400u, ex.qual));
                assert(nvmx_return_from_l2(&c->vmcs));
                if (vc.hw()->drain_nested_l2() != syle::hv_status::ok)
                    return syle::exit_act::fault;
                syle::hv_gprs g{};
                (void)vc.hw()->get_regs(g);
                uint64_t host_rip = 0u;
                assert(nvmx_peek(&c->vmcs, 0x6c16u, &host_rip));
                g.rip = host_rip;
                (void)vc.hw()->set_regs(g);
                return syle::exit_act::cont;
            }
            ++c->l1_exits;
            syle::hv_gprs g{};
            (void)vc.hw()->get_regs(g);
            enum nvmx_op op = NVMX_ON;
            if (ex.raw_reason == 19u) op = NVMX_CLEAR;
            else if (ex.raw_reason == 20u) op = NVMX_LAUNCH;
            else if (ex.raw_reason == 21u) op = NVMX_PTRLD;
            else if (ex.raw_reason == 25u) op = NVMX_WRITE;
            else if (ex.raw_reason == 26u) op = NVMX_OFF;
            else if (ex.raw_reason == 27u) op = NVMX_ON;
            else return syle::exit_act::fault;

            const uint64_t operand = ex.guest_phys ? ex.guest_phys : g.rax;
            if (op == NVMX_ON && (!c->initialized || !c->vmcs.root)) {
                const uint64_t init_vmcs = (operand == UINT64_C(0x1000)) ? UINT64_C(0x2000) : UINT64_C(0x1000);
                assert(nvmx_init(&c->vmcs, operand, init_vmcs, 48u));
                c->initialized = true;
            }
            if ((op == NVMX_CLEAR || op == NVMX_PTRLD) && c->initialized && c->vmcs.root &&
                !c->vmcs.active && c->vmcs.current == NVMX_NONE && operand != c->vmcs.vmcs_region) {
                assert(nvmx_bind_cleared(&c->vmcs, operand, nullptr));
            }
            struct nvmx_request req{};
            req.op = op;
            req.operand = operand;
            req.field = g.rdx;
            req.value = g.rax;
            req.flags = g.rflags;
            req.region_revision = NVMX_REVISION;
            const struct nvmx_result res = nvmx_execute(&c->vmcs, req);
            if (res.status == NVMX_SUCCESS && op == NVMX_OFF)
                c->initialized = false;
            if (res.status == NVMX_ENTRY_REQUEST) {
                syle::hv_gprs l2_gprs = g;
                syle::hv_sregs l2_sregs{};
                uint64_t l2_rip = 0u;
                if (nvmx_peek(&c->vmcs, 0x681eu, &l2_rip)) l2_gprs.rip = l2_rip;
                const uint64_t l1_gpa = c->vmcs.current;
                syle::hv_nested_l2_ctx l2_ctx{};
                l2_ctx.gprs = l2_gprs;
                l2_ctx.sregs = l2_sregs;
                l2_ctx.cr0_read_shadow = l2_sregs.cr0;
                l2_ctx.cr4_read_shadow = l2_sregs.cr4;
                if (vc.hw()->sync_nested_l2_vmcs_ctx(UINT64_C(0x40000), l2_ctx) != syle::hv_status::ok ||
                    vc.hw()->enter_nested_l2(l1_gpa, UINT64_C(0x40000)) != syle::hv_status::ok)
                    return syle::exit_act::fault;
                assert(nvmx_entry_commit(&c->vmcs));
                return syle::exit_act::cont;
            }
            assert(res.status == NVMX_SUCCESS);
            g.rflags = res.flags;
            g.rip += ex.insn_len;
            (void)vc.hw()->set_regs(g);
            return syle::exit_act::cont;
        };
        auto nested_msr_fn = [](void *raw, uint32_t msr, uint64_t &val) noexcept -> bool {
            auto *c = static_cast<real_nested_ctx *>(raw);
            ++c->msr_reads;
            if (msr == 0x3au) { val = UINT64_C(0x5); return true; }
            if (msr == 0x480u) { val = UINT64_C(0x000100000053594c); return true; }
            return false;
        };

        syle::vm vm23;
        nested_hvcpu hw23;
        auto *vc23 = vm23.create_cpu(0u, hw23);
        assert(vc23 && !vc23->nested_backed());
        vc23->bind_nested_sink({&nctx, nested_exit_fn, nested_msr_fn});
        assert(vc23->nested_backed());

        // 23a. CPUID leaf 1 advertises VMX (ECX bit 5) when nested sink is bound.
        syle::hv_exit ex{};
        hw23.regs.rax = 1u;
        hw23.next_exit = {};
        hw23.next_exit.reason = syle::exit_reason::cpuid;
        hw23.next_exit.insn_len = 2u;
        assert(vm23.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert((hw23.regs.rcx & (1u << 5)) != 0u);

        // 23b. VMX capability MSR 0x480 and IA32_FEATURE_CONTROL 0x3a route to nested_sink::read_msr.
        hw23.regs.rcx = 0x480u;
        hw23.next_exit.reason = syle::exit_reason::msr_read;
        assert(vm23.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(nctx.msr_reads == 1u && hw23.regs.rax == UINT64_C(0x0053594c) && hw23.regs.rdx == UINT64_C(0x00010000));

        // 23c. Real VMXON -> VMCLEAR -> VMPTRLD -> VMWRITE(HOST_RIP) -> VMLAUNCH -> active L2.
        hw23.regs.rax = UINT64_C(0x10000);
        hw23.next_exit = {};
        hw23.next_exit.reason = syle::exit_reason::nested;
        hw23.next_exit.raw_reason = 27u; /* VMXON */
        hw23.next_exit.insn_len = 4u;
        assert(vm23.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(nctx.initialized && nctx.vmcs.root);

        hw23.regs.rax = UINT64_C(0x20000);
        hw23.next_exit.raw_reason = 19u; /* VMCLEAR */
        assert(vm23.step_cpu(0u, 0u, ex) == syle::exit_act::cont);

        hw23.regs.rax = UINT64_C(0x20000);
        hw23.next_exit.raw_reason = 21u; /* VMPTRLD */
        assert(vm23.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(nctx.vmcs.active && nctx.vmcs.current == UINT64_C(0x20000));

        hw23.regs.rdx = 0x6c16u; /* HOST_RIP */
        hw23.regs.rax = UINT64_C(0x9000);
        hw23.next_exit.raw_reason = 25u; /* VMWRITE */
        assert(vm23.step_cpu(0u, 0u, ex) == syle::exit_act::cont);

        hw23.regs.rdx = 0x681eu; /* GUEST_RIP */
        hw23.regs.rax = UINT64_C(0x7000);
        hw23.next_exit.raw_reason = 25u; /* VMWRITE */
        assert(vm23.step_cpu(0u, 0u, ex) == syle::exit_act::cont);

        hw23.next_exit.raw_reason = 20u; /* VMLAUNCH */
        assert(vm23.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(hw23.sync_l2_calls == 1u && hw23.last_synced_l2_rip == UINT64_C(0x7000));
        assert(hw23.enter_l2_calls == 1u && hw23.nested_l2_active() && nctx.vmcs.running);
        assert(hw23.last_l1_gpa == UINT64_C(0x20000) && hw23.last_l2_pa == UINT64_C(0x40000));

        // 23d. Subsequent exit while L2 is active reflects into VMCS12 and drains L2 back to L1 HOST_RIP.
        hw23.next_exit = {};
        hw23.next_exit.reason = syle::exit_reason::hlt;
        hw23.next_exit.raw_reason = 12u;
        assert(vm23.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(nctx.l2_exits == 1u && hw23.drain_l2_calls == 1u && !hw23.nested_l2_active());
        assert(!nctx.vmcs.running && hw23.regs.rip == UINT64_C(0x9000));
        uint64_t reflected_reason = 0u;
        assert(nvmx_peek(&nctx.vmcs, 0x4402u, &reflected_reason) && reflected_reason == 12u);

        // 23e. VMXOFF followed by VMXON with a new VMXON region re-initializes cleanly.
        hw23.next_exit = {};
        hw23.next_exit.reason = syle::exit_reason::nested;
        hw23.next_exit.raw_reason = 26u; /* VMXOFF */
        hw23.next_exit.insn_len = 3u;
        assert(vm23.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(!nctx.vmcs.root && !nctx.initialized);

        hw23.regs.rax = UINT64_C(0x50000);
        hw23.next_exit.raw_reason = 27u; /* VMXON */
        hw23.next_exit.insn_len = 4u;
        assert(vm23.step_cpu(0u, 0u, ex) == syle::exit_act::cont);
        assert(nctx.initialized && nctx.vmcs.root && nctx.vmcs.on_region == UINT64_C(0x50000));

        assert(vm23.destroy_cpu(0u));
    }

    // 24. vmm::detach_memory() allows detaching vmem after vCPUs are destroyed and re-attaching fresh memory.
    {
        vmm_box vmm24_box(1u);
        auto &vmm24 = *vmm24_box;
        const ::hv_instance_service svc24{[](void *) noexcept -> int { return 0; }};
        static const uint8_t tag24a = 0;
        static const uint8_t tag24b = 0;
        struct mmu24_state {
            bool is_closed{false};
        } mstate24{};
        static constexpr syle::hv_mmu_ops mmu24_ops{
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            [](void *ctx) noexcept -> bool { return !static_cast<mmu24_state *>(ctx)->is_closed; },
            [](void *) noexcept -> bool { return true; },
            [](void *) noexcept -> bool { return true; },
            [](void *ctx) noexcept -> bool {
                static_cast<mmu24_state *>(ctx)->is_closed = true;
                return true;
            },
            [](const void *ctx) noexcept -> bool { return !static_cast<const mmu24_state *>(ctx)->is_closed; },
            [](const void *) noexcept -> bool { return false; },
            [](const void *ctx) noexcept -> bool { return static_cast<const mmu24_state *>(ctx)->is_closed; },
            [](const void *) noexcept -> uint64_t { return UINT64_C(0x100000); },
        };
        const ::hv_instance_resources res24{
            [](void *) -> int { return 0; },
            [](void *) -> int { return 0; },
        };
        assert(vmm24.initialize(1u, &kStubBackend, nullptr, &res24, nullptr));
        assert(vmm24.enable() == 0);
        syle::hv_mmu mmu24(&mstate24, &mmu24_ops);
        syle::memory_binding_hooks hooks24{};
        hooks24.tag = &tag24a;
        hooks24.context = &vmm24;
        const void *prov24 = nullptr;
        auto *mem24 = vmm24.attach_memory(mmu24, &tag24a, &svc24, hooks24, &prov24);
        assert(mem24 != nullptr && vmm24.memory() == mem24);
        assert(!vmm24.detach_memory(&tag24b));
        assert(mem24->try_close());
        assert(vmm24.detach_memory(&tag24a));
        assert(vmm24.memory() == nullptr && vmm24.can_bind_memory(true));

        mstate24.is_closed = false;
        auto *mem24_re = vmm24.attach_memory(mmu24, &tag24a, &svc24, hooks24, &prov24);
        assert(mem24_re != nullptr && vmm24.memory() == mem24_re);
        assert(mem24_re->try_close());
        assert(vmm24.detach_memory(&tag24a));
        assert(vmm24.disable() == 0);
        assert(vmm24.shutdown() == 0);
        assert(vmm24.exit_manager() == 0);
    }

    // 24b. vmm::disable() / shutdown() allows backend.release() to try_close() and detach_memory() during DRAINING.
    {
        struct drain_mem_ctx {
            syle::vmm *owner{};
            const void *tag{};
            bool detached{false};
        } dmctx{};
        static const guest_backend kDrainMemBe{
            [](void *, uint64_t) { return 0; },
            [](void *) { return 0; },
            [](void *) { return 0; },
            [](void *raw) {
                auto &c = *static_cast<drain_mem_ctx *>(raw);
                if (auto *m = c.owner->memory()) {
                    if (!m->closed() && !m->try_close())
                        return -1;
                    if (!c.owner->detach_memory(c.tag))
                        return -1;
                    c.detached = true;
                }
                return 0;
            },
            nullptr,
            nullptr,
            nullptr,
        };
        vmm_box vmm24b_box(1u);
        auto &vmm24b = *vmm24b_box;
        const ::hv_instance_service svc24b{[](void *) noexcept -> int { return 0; }};
        static const uint8_t tag24c = 0;
        dmctx.owner = &vmm24b;
        dmctx.tag = &tag24c;
        struct mmu24b_state {
            bool is_closed{false};
        } mstate24b{};
        static constexpr syle::hv_mmu_ops mmu24b_ops{
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            [](void *ctx) noexcept -> bool { return !static_cast<mmu24b_state *>(ctx)->is_closed; },
            [](void *) noexcept -> bool { return true; },
            [](void *) noexcept -> bool { return true; },
            [](void *ctx) noexcept -> bool {
                static_cast<mmu24b_state *>(ctx)->is_closed = true;
                return true;
            },
            [](const void *ctx) noexcept -> bool { return !static_cast<const mmu24b_state *>(ctx)->is_closed; },
            [](const void *) noexcept -> bool { return false; },
            [](const void *ctx) noexcept -> bool { return static_cast<const mmu24b_state *>(ctx)->is_closed; },
            [](const void *) noexcept -> uint64_t { return UINT64_C(0x200000); },
        };
        const ::hv_instance_resources res24b{
            [](void *) -> int { return 0; },
            [](void *) -> int { return 0; },
        };
        assert(vmm24b.initialize(1u, &kDrainMemBe, &dmctx, &res24b, nullptr));
        assert(vmm24b.enable() == 0);
        syle::hv_mmu mmu24b(&mstate24b, &mmu24b_ops);
        syle::memory_binding_hooks hooks24b{};
        hooks24b.tag = &tag24c;
        hooks24b.context = &vmm24b;
        const void *prov24b = nullptr;
        assert(vmm24b.attach_memory(mmu24b, &tag24c, &svc24b, hooks24b, &prov24b) != nullptr);
        assert(vmm24b.call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE) > 0);
        assert(vmm24b.disable() == 0);
        assert(dmctx.detached && mstate24b.is_closed && vmm24b.memory() == nullptr);
        assert(vmm24b.shutdown() == 0);
        assert(vmm24b.exit_manager() == 0);
    }

    // 25. v15 regression: vcpu::step_once dispatches exit_reason::ept_npt_violation & mmio to bus::mmio
    {
        struct mmio_hwcpu final : public syle::vp {
            syle::hv_gprs regs{};
            syle::hv_sregs sregs{};
            syle::hv_exit next_exit{};
            syle::hv_status bind_pcpu(uint32_t) noexcept override { return syle::hv_status::ok; }
            syle::hv_status get_regs(syle::hv_gprs &r) const noexcept override { r = regs; return syle::hv_status::ok; }
            syle::hv_status set_regs(const syle::hv_gprs &r) noexcept override { regs = r; return syle::hv_status::ok; }
            syle::hv_status get_sregs(syle::hv_sregs &s) const noexcept override { s = sregs; return syle::hv_status::ok; }
            syle::hv_status run(syle::hv_exit &out) noexcept override { out = next_exit; return syle::hv_status::ok; }
        } hw;
        hw.sregs.efer = 0x500u;
        hw.sregs.cs.attr = 0xa09bu;

        uint8_t guest_code[64]{};
        uint32_t fb_word = 0u;
        syle::bus dev_bus;
        syle::virq irq_ctrl;
        static constexpr syle::dev_ops kFbOps{
            nullptr,
            [](void *ctx, uint64_t gpa, uint8_t width, bool write, uint64_t &val) noexcept -> bool {
                if (gpa < UINT64_C(0xfd000000) || gpa + width > UINT64_C(0xfd000004))
                    return false;
                auto *fb = static_cast<uint8_t *>(ctx) + (gpa - UINT64_C(0xfd000000));
                if (write) {
                    for (uint8_t i = 0u; i < width; ++i)
                        fb[i] = static_cast<uint8_t>((val >> (i * 8u)) & 0xffu);
                } else {
                    uint64_t out = 0u;
                    for (uint8_t i = 0u; i < width; ++i)
                        out |= static_cast<uint64_t>(fb[i]) << (i * 8u);
                    val = out;
                }
                return true;
            },
            nullptr,
            nullptr,
        };
        assert(dev_bus.register_mmio(UINT64_C(0xfd000000), 4u, &fb_word, &kFbOps));

        syle::vcpu vc(0u, hw);
        assert(vc.init(0u, syle::cpu_role::bsp));
        vc.bind_guest_mem_sink({
            guest_code,
            [](void *ctx, uint64_t gva, void *out, size_t len, const syle::hv_sregs &) noexcept -> bool {
                if (gva + len > 64u)
                    return false;
                const auto *src = static_cast<const uint8_t *>(ctx) + gva;
                auto *dst = static_cast<uint8_t *>(out);
                for (size_t i = 0u; i < len; ++i)
                    dst[i] = src[i];
                return true;
            },
            nullptr,
        });

        // Case A: mov dword ptr [rbx], eax (89 03)
        guest_code[0] = 0x89u;
        guest_code[1] = 0x03u;
        hw.regs.rip = 0u;
        hw.regs.rax = 0x12345678u;
        hw.next_exit = {};
        hw.next_exit.reason = syle::exit_reason::ept_npt_violation;
        hw.next_exit.guest_phys = UINT64_C(0xfd000000);
        hw.next_exit.qual = 2u;
        syle::hv_exit ex{};
        assert(vc.step_once(0u, 0u, dev_bus, irq_ctrl, ex) == syle::exit_act::cont);
        assert(fb_word == 0x12345678u && hw.regs.rip == 2u);

        // Case B: movzx ecx, byte ptr [rbx+1] (0f b6 4b 01)
        guest_code[2] = 0x0fu;
        guest_code[3] = 0xb6u;
        guest_code[4] = 0x4bu;
        guest_code[5] = 0x01u;
        hw.regs.rcx = UINT64_C(0xffffffffffffffff);
        hw.next_exit.reason = syle::exit_reason::mmio;
        hw.next_exit.guest_phys = UINT64_C(0xfd000001);
        hw.next_exit.qual = 1u;
        assert(vc.step_once(0u, 0u, dev_bus, irq_ctrl, ex) == syle::exit_act::cont);
        assert(hw.regs.rcx == 0x56u && hw.regs.rip == 6u);

        // Case C: rep stosd (f3 ab) with rcx=2 -> advances rdi by 4, decrements rcx to 1, holds rip
        guest_code[6] = 0xf3u;
        guest_code[7] = 0xabu;
        hw.regs.rax = 0xaabbccddu;
        hw.regs.rcx = 2u;
        hw.regs.rdi = UINT64_C(0xfd000000);
        hw.next_exit.reason = syle::exit_reason::ept_npt_violation;
        hw.next_exit.guest_phys = UINT64_C(0xfd000000);
        hw.next_exit.qual = 2u;
        assert(vc.step_once(0u, 0u, dev_bus, irq_ctrl, ex) == syle::exit_act::cont);
        assert(fb_word == 0xaabbccddu && hw.regs.rcx == 1u && hw.regs.rdi == UINT64_C(0xfd000004) && hw.regs.rip == 6u);

        // Case D (v16): 32-bit addr override (0x67) + FS segment override (0x64) MOVSD (0xa5) + EPT insn-fetch reject
        guest_code[8] = 0x67u;
        guest_code[9] = 0x64u;
        guest_code[10] = 0xa5u;
        guest_code[20] = 0x88u;
        guest_code[21] = 0x77u;
        guest_code[22] = 0x66u;
        guest_code[23] = 0x55u;
        hw.sregs.fs.base = 0x10u;
        hw.regs.rip = 8u;
        hw.regs.rsi = UINT64_C(0xdeadbeef00000004);
        hw.regs.rdi = UINT64_C(0xdeadbeef00000020);
        hw.next_exit.reason = syle::exit_reason::ept_npt_violation;
        hw.next_exit.guest_phys = UINT64_C(0xfd000000);
        hw.next_exit.qual = 2u; /* write to MMIO from FS:ESI (0x10 + 0x04 = 20) */
        fb_word = 0u;
        assert(vc.step_once(0u, 0u, dev_bus, irq_ctrl, ex) == syle::exit_act::cont);
        assert(fb_word == 0x55667788u && hw.regs.rsi == 0x8u && hw.regs.rdi == 0x24u && hw.regs.rip == 11u);
        /* Instruction-fetch EPT violation (qual=4) must NOT decode CS:RIP as MMIO */
        hw.regs.rip = 8u;
        hw.next_exit.qual = 4u;
        assert(vc.step_once(0u, 0u, dev_bus, irq_ctrl, ex) == syle::exit_act::fault);
        assert(dev_bus.try_close_all());
    }

    // v17 regression: exit_reason::none (e.g. internal shadow-EPT fill) must not invoke _nested.handle_exit
    {
        struct nested_none_hw final : public syle::vp {
            bool nested_l2_active() const noexcept override { return true; }
            syle::hv_status bind_pcpu(uint32_t) noexcept override { return syle::hv_status::ok; }
            syle::hv_status run(syle::hv_exit &out) noexcept override {
                out = {};
                out.reason = syle::exit_reason::none;
                return syle::hv_status::ok;
            }
        } nhw;
        syle::vcpu nvc(0u, nhw, nullptr);
        bool nested_called = false;
        syle::vcpu::nested_sink nhooks{};
        nhooks.ctx = &nested_called;
        nhooks.handle_exit = [](void *c, syle::vcpu &, const syle::hv_exit &) noexcept -> syle::exit_act {
            *static_cast<bool *>(c) = true;
            return syle::exit_act::fault;
        };
        nvc.bind_nested_sink(nhooks);
        syle::bus nbus{};
        syle::virq nirq{};
        syle::hv_exit nex{};
        assert(nvc.step_once(0u, 0u, nbus, nirq, nex) == syle::exit_act::cont);
        assert(!nested_called);
    }

    // vmm::mgr::slot re-initialization lifecycle guard: reject re-init while disabled/enabled, allow after shutdown.
    {
        vmm_box guard_box(1);
        auto &gm = *guard_box;
        unsigned b1_calls = 0u, b2_calls = 0u;
        const guest_backend b1{
            [](void *c, uint64_t) -> int { ++*static_cast<unsigned *>(c); return 0; },
            [](void *) -> int { return 0; },
            [](void *) -> int { return 0; },
            [](void *c) -> int { ++*static_cast<unsigned *>(c); return 0; },
            nullptr,
            nullptr,
            nullptr,
        };
        const guest_backend b2{
            [](void *c, uint64_t) -> int { ++*static_cast<unsigned *>(c); return 0; },
            [](void *) -> int { return 0; },
            [](void *) -> int { return 0; },
            [](void *c) -> int { ++*static_cast<unsigned *>(c); return 0; },
            nullptr,
            nullptr,
            nullptr,
        };
        assert(gm.initialize(1, &b1, &b1_calls, nullptr, nullptr));
        assert(!gm.initialize(1, &b2, &b2_calls, nullptr, nullptr));
        assert(gm.enable() == 0);
        const int64_t h1 = gm.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h1 > 0 && b1_calls == 1u && b2_calls == 0u);
        assert(!gm.initialize(1, &b2, &b2_calls, nullptr, nullptr));
        assert(gm.shutdown() == 0);
        assert(b1_calls == 2u && b2_calls == 0u);
        assert(gm.initialize(1, &b2, &b2_calls, nullptr, nullptr));
        assert(gm.enable() == 0);
        const int64_t h2 = gm.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(h2 > 0 && b2_calls == 1u);
        assert(gm.shutdown() == 0);
    }

    // 27. vm_host_ops regression: aligned tsc_origin (no double subtraction), pause/resume,
    // one-shot bind_host_ops enforcement, and clean re-bind across repeated CREATE/DESTROY.
    {
        struct ops_hvcpu final : syle::vp {
            syle::hv_gprs regs{};
            syle::hv_sregs sregs{};
            syle::hv_exit next_exit{};
            syle::hv_status get_regs(syle::hv_gprs &out) const noexcept override { out = regs; return syle::hv_status::ok; }
            syle::hv_status set_regs(const syle::hv_gprs &in) noexcept override { regs = in; return syle::hv_status::ok; }
            syle::hv_status get_sregs(syle::hv_sregs &out) const noexcept override { out = sregs; return syle::hv_status::ok; }
            syle::hv_status set_sregs(const syle::hv_sregs &in) noexcept override { sregs = in; return syle::hv_status::ok; }
            syle::hv_status run(syle::hv_exit &out) noexcept override { out = next_exit; return syle::hv_status::ok; }
            bool has_typed_backend() const noexcept override { return true; }
            syle::hv_status bind_pcpu(uint32_t) noexcept override { return syle::hv_status::ok; }
            int32_t bound_pcpu() const noexcept override { return 0; }
        };

        uint64_t host_now_ns = 1000u; /* Non-zero elapsed time since host_tsc_origin before VM bind. */
        constexpr uint64_t host_tsc_origin = 10000u;
        constexpr uint64_t host_tsc_khz = 2000000u; /* 2.0 GHz: 2 ticks == 1 ns */
        auto sampler = [](void *ctx, uint64_t &out_ns, uint64_t &out_epoch) noexcept -> bool {
            out_ns = *static_cast<const uint64_t *>(ctx);
            out_epoch = 1u;
            return true;
        };

        syle::vmm vmm27(1u);
        const ::guest_backend gb27{
            [](void *, uint64_t) -> int { return 0; },
            [](void *) -> int { return 0; },
            [](void *) -> int { return 0; },
            [](void *) -> int { return 0; },
            nullptr, nullptr, nullptr,
        };
        const ::hv_instance_resources hr27{
            [](void *) -> int { return 0; },
            [](void *) -> int { return 0; },
        };
        assert(vmm27.initialize(1u, &gb27, nullptr, &hr27, nullptr));
        assert(vmm27.enable() == 0);

        const int64_t h1 = vmm27.call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
        assert(h1 > 0);
        ops_hvcpu hw0{}, hw1{};
        auto *c0 = vmm27.create_cpu(0u, hw0);
        assert(c0 != nullptr);

        syle::vm_host_ops ops27{};
        ops27.clock = {&host_now_ns, sampler, host_tsc_origin, host_tsc_khz, true};
        assert(vmm27.bind_vm_host_ops(ops27));
        /* One-shot: rebinding before teardown must fail without altering existing or future CPUs. */
        assert(!vmm27.bind_vm_host_ops(syle::vm_host_ops{}));
        auto *c1 = vmm27.create_cpu(1u, hw1);
        assert(c1 != nullptr);

        /* Start -> Stop -> advance host 500ns while paused -> Start (offset_ns == 1000 + 500 == 1500ns). */
        assert(vmm27.call(1u, SYLE_GUEST_START, static_cast<uint64_t>(h1), 0u) == 0);
        assert(vmm27.call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(h1), 0u) == 0);
        host_now_ns = 1500u;
        assert(vmm27.call(1u, SYLE_GUEST_START, static_cast<uint64_t>(h1), 0u) == 0);

        syle::hv_exit ex27{};
        hw0.regs.rcx = 0x832u;
        hw0.regs.rax = 0x62u;
        hw0.regs.rdx = 0u;
        hw0.next_exit.reason = syle::exit_reason::msr_write;
        assert(vmm27.step_cpu(0u, 0u, ex27) == syle::exit_act::cont);

        /* +4000 ticks above host_tsc_origin == 2000ns host time -> minus 1500ns vclock offset == 500ns. */
        hw0.regs.rcx = 0x6e0u;
        hw0.regs.rax = host_tsc_origin + 4000u;
        hw0.regs.rdx = 0u;
        assert(vmm27.step_cpu(0u, 0u, ex27) == syle::exit_act::cont);
        assert(c0->timer().deadline_ns() == 500u);

        assert(vmm27.call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(h1), 0u) == 0);
        assert(vmm27.destroy_cpu(1u));
        assert(vmm27.destroy_cpu(0u));
        assert(vmm27.call(1u, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h1), 0u) == 0);

        /* Repeated CREATE after large host time advance: bind_vm_host_ops allowed again and aligned. */
        host_now_ns = 5000u;
        const int64_t h2 = vmm27.call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
        assert(h2 > h1);
        assert(vmm27.bind_vm_host_ops(ops27));
        assert(!vmm27.bind_vm_host_ops(ops27));
        auto *c0b = vmm27.create_cpu(0u, hw0);
        assert(c0b != nullptr);
        assert(vmm27.call(1u, SYLE_GUEST_START, static_cast<uint64_t>(h2), 0u) == 0);

        /* +11000 ticks above host_tsc_origin == 5500ns host time -> minus 5000ns origin == 500ns. */
        hw0.regs.rcx = 0x6e0u;
        hw0.regs.rax = host_tsc_origin + 11000u;
        hw0.regs.rdx = 0u;
        assert(vmm27.step_cpu(0u, 0u, ex27) == syle::exit_act::cont);
        assert(c0b->timer().deadline_ns() == 500u);

        assert(vmm27.call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(h2), 0u) == 0);
        assert(vmm27.destroy_cpu(0u));
        assert(vmm27.call(1u, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h2), 0u) == 0);

        // 27b. DESTROY clears host ops/frequency/timer on surviving vCPUs (generic VMM path).
        const int64_t h3 = vmm27.call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
        assert(h3 > h2);
        auto *c3 = vmm27.create_cpu(0u, hw0);
        assert(c3 != nullptr);
        unsigned old_mem_calls = 0u;
        uint64_t gen3_now_ns = 0u;
        syle::vm_host_ops ops_custom{};
        ops_custom.clock = {&gen3_now_ns, sampler, 0u, 3100000u, true}; /* 3.1 GHz */
        ops_custom.guest_mem.ctx = &old_mem_calls;
        ops_custom.guest_mem.read_gva = [](void *ctx, uint64_t, void *, size_t, const syle::hv_sregs &) noexcept -> bool {
            ++*static_cast<unsigned *>(ctx);
            return true;
        };
        assert(vmm27.bind_vm_host_ops(ops_custom));
        assert(c3->tsc_khz() == 3100000u);
        /* Arm timer at virtual now = 1000ns so timer._last_now_ns == 1000 before DESTROY. */
        assert(vmm27.call(1u, SYLE_GUEST_START, static_cast<uint64_t>(h3), 0u) == 0);
        gen3_now_ns = 1000u;
        hw0.next_exit = {};
        hw0.next_exit.reason = syle::exit_reason::msr_write;
        hw0.regs.rcx = 0x6e0u;
        hw0.regs.rax = 6200u; /* 2000ns at 3.1 GHz */
        hw0.regs.rdx = 0u;
        assert(vmm27.step_cpu(0u, 0u, ex27) == syle::exit_act::cont);
        assert(c3->timer().last_now_ns() == 1000u && c3->timer().armed() && !c3->timer().failed());
        /* DESTROY without destroying software vCPU 0. */
        assert(vmm27.call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(h3), 0u) == 0);
        assert(vmm27.call(1u, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h3), 0u) == 0);
        assert(c3->tsc_khz() == 2000000u && c3->timer().last_now_ns() == 0u && !c3->timer().armed() &&
               !c3->timer().failed());
        const int64_t h4 = vmm27.call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
        assert(h4 > h3);
        uint64_t gen4_now_ns = 0u;
        syle::vm_host_ops ops_gen4{};
        ops_gen4.clock = {&gen4_now_ns, sampler, 0u, 0u, true}; /* default 2.0 GHz, virtual clock restarts at 0 */
        assert(vmm27.bind_vm_host_ops(ops_gen4));
        auto *c4 = vmm27.create_cpu(1u, hw1);
        assert(c4 != nullptr);
        assert(c3->tsc_khz() == 2000000u && c4->tsc_khz() == 2000000u);
        /* Second generation writes deadline at now=0ns: must arm cleanly without backwards-time fault. */
        assert(vmm27.call(1u, SYLE_GUEST_START, static_cast<uint64_t>(h4), 0u) == 0);
        hw0.next_exit = {};
        hw0.next_exit.reason = syle::exit_reason::msr_write;
        hw0.regs.rcx = 0x6e0u;
        hw0.regs.rax = 1000u; /* 500ns at 2.0 GHz */
        hw0.regs.rdx = 0u;
        assert(vmm27.step_cpu(0u, 0u, ex27) == syle::exit_act::cont);
        assert(!c3->timer().failed() && c3->timer().armed() && c3->timer().deadline_ns() == 500u);
        /* Trigger a string OUTS on surviving CPU0: old guest_mem.read_gva must NOT be called. */
        hw0.next_exit = {};
        hw0.next_exit.reason = syle::exit_reason::io;
        hw0.next_exit.qual = (UINT64_C(0x3f8) << 16) | (UINT64_C(1) << 4); /* 1-byte OUTS to 0x3f8 */
        hw0.next_exit.insn_len = 1u;
        (void)vmm27.step_cpu(0u, 0u, ex27);
        assert(old_mem_calls == 0u);
        assert(vmm27.call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(h4), 0u) == 0);
        assert(vmm27.destroy_cpu(1u));
        assert(vmm27.destroy_cpu(0u));
        assert(vmm27.call(1u, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h4), 0u) == 0);

        // 27c. Clock start() failure rolls back vclock so subsequent memory-only retry + STOP stays healthy.
        const int64_t h5 = vmm27.call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
        assert(h5 > h4);
        syle::vm_host_ops ops_bad_clk{};
        ops_bad_clk.clock.sample_ns = [](void *, uint64_t &, uint64_t &) noexcept -> bool { return false; };
        assert(!vmm27.bind_vm_host_ops(ops_bad_clk));
        syle::vm_host_ops ops_mem_only{};
        ops_mem_only.guest_mem.ctx = &old_mem_calls;
        ops_mem_only.guest_mem.read_gva = [](void *, uint64_t, void *, size_t, const syle::hv_sregs &) noexcept -> bool {
            return true;
        };
        assert(vmm27.bind_vm_host_ops(ops_mem_only));
        assert(vmm27.call(1u, SYLE_GUEST_START, static_cast<uint64_t>(h5), 0u) == 0);
        assert(vmm27.call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(h5), 0u) == 0);
        assert(vmm27.call(1u, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h5), 0u) == 0);

        // 27d. Reentrant DESTROY and legacy bind_clock_sampler() from clock sampler are both rejected.
        const int64_t h6 = vmm27.call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
        assert(h6 > h5);
        struct reenter_ctx {
            syle::vmm *vmm_ptr;
            uint64_t handle;
            int64_t destroy_rc;
            bool legacy_rebind_ok;
            unsigned calls;
        } rctx{&vmm27, static_cast<uint64_t>(h6), 0, true, 0u};
        syle::vm_host_ops ops_reenter{};
        ops_reenter.clock.ctx = &rctx;
        ops_reenter.clock.sample_ns = [](void *raw, uint64_t &out_ns, uint64_t &out_epoch) noexcept -> bool {
            auto *rc = static_cast<reenter_ctx *>(raw);
            if (++rc->calls == 1u) {
                rc->destroy_rc = rc->vmm_ptr->call(1u, SYLE_GUEST_DESTROY, rc->handle, 0u);
                rc->legacy_rebind_ok = rc->vmm_ptr->bind_clock_sampler(
                    [](void *, uint64_t &ns, uint64_t &ep) noexcept -> bool {
                        ns = 999u;
                        ep = 2u;
                        return true;
                    },
                    nullptr, true);
            }
            out_ns = 100u;
            out_epoch = 1u;
            return true;
        };
        assert(vmm27.bind_vm_host_ops(ops_reenter));
        assert(rctx.destroy_rc == -SYLE_GUEST_EBUSY);
        assert(!rctx.legacy_rebind_ok);
        uint64_t now_after_reenter = 999u;
        assert(vmm27.clock_now_ns(now_after_reenter) && !vmm27.clock().failed());
        assert(vmm27.call(1u, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h6), 0u) == 0);
        assert(vmm27.shutdown() == 0);

        // 27e. Binding inside backend.prepare() during CREATE remains permitted.
        syle::vmm vmm27p(1u);
        struct prep_ctx {
            syle::vmm *vmm_ptr;
            uint64_t *now_ptr;
            syle::vclock::sample_fn sample;
            bool bound_ok{};
        } pctx{&vmm27p, &host_now_ns, sampler, false};
        const ::guest_backend gb27p{
            [](void *raw, uint64_t) -> int {
                auto *pc = static_cast<prep_ctx *>(raw);
                syle::vm_host_ops pops{};
                pops.clock = {pc->now_ptr, pc->sample, host_tsc_origin, host_tsc_khz, true};
                pc->bound_ok = pc->vmm_ptr->bind_vm_host_ops(pops);
                return pc->bound_ok ? 0 : -1;
            },
            [](void *) -> int { return 0; },
            [](void *) -> int { return 0; },
            [](void *) -> int { return 0; },
            nullptr, nullptr, nullptr,
        };
        assert(vmm27p.initialize(1u, &gb27p, &pctx, &hr27, nullptr));
        assert(vmm27p.enable() == 0);
        const int64_t hp = vmm27p.call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
        assert(hp > 0 && pctx.bound_ok);
        assert(!vmm27p.bind_vm_host_ops(syle::vm_host_ops{}));
        assert(vmm27p.call(1u, SYLE_GUEST_DESTROY, static_cast<uint64_t>(hp), 0u) == 0);
        assert(vmm27p.shutdown() == 0);
    }

    std::puts("vmm_mach: memmgr/devmgr policy & quarantine, 4-layer mach build/reset/DMA-first teardown PASS");
    return 0;
}
