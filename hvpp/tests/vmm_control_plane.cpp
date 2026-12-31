#include <atomic>
#include <cassert>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits.h>
#include <sys/wait.h>
#include <thread>
#include <type_traits>
#include <unistd.h>

#include "../hv/mmu.hpp"
#include "../vm/devices/fw_devs.hpp"
#include "../vmm/admit.hpp"
#include "../vmm/assembly.hpp"
#include "../vmm/mgr.hpp"
#include "../vmm/quota.hpp"
#include "../vmm/sched.hpp"

// 验证静态零初始化 .bss 约束（constinit，无静态构造函数）。
constinit vmm::quota g_constinit_quota{};
constinit vmm::admit g_constinit_admit{};
constinit vmm::assembly_receipt g_constinit_receipt{};

namespace {

    // 验证 syle::vm 已剥离控制面 call()/owner_exit() 接口。
    template <class T>
    concept has_vm_call = requires(T &v) {
        v.call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
    };
    template <class T>
    concept has_vm_owner_exit = requires(T &v) {
        v.owner_exit(1u);
    };
    static_assert(!has_vm_call<syle::vm>, "vm 不得再持有公开控制面 call() 状态机");
    static_assert(!has_vm_owner_exit<syle::vm>, "vm 不得再持有 owner_exit() 控制面接口");

    // 验证 vmm::mgr 已移除原始 mem()/dev() 暴露接口。
    template <class T>
    concept has_mgr_raw_mem = requires(T &m) { m.mem(); };
    template <class T>
    concept has_mgr_raw_dev = requires(T &m) { m.dev(); };
    static_assert(!has_mgr_raw_mem<vmm::mgr>, "vmm::mgr 不得再直接暴露 mem() 原始引用");
    static_assert(!has_mgr_raw_dev<vmm::mgr>, "vmm::mgr 不得再直接暴露 dev() 原始引用");
    static_assert(!has_mgr_raw_mem<vmm::mgr::slot>, "vmm::mgr::slot 不得直接暴露 mem()");
    static_assert(!has_mgr_raw_dev<vmm::mgr::slot>, "vmm::mgr::slot 不得直接暴露 dev()");

    template <class T>
    concept has_cfg_vcpus = requires(T &c) { c.vcpus; };
    template <class T>
    concept has_cfg_nested = requires(T &c) { c.nested; };
    static_assert(!has_cfg_vcpus<vmm::assembly_cfg>, "assembly_cfg 不得保留未兑现的 vcpus 字段");
    static_assert(!has_cfg_nested<vmm::assembly_cfg>, "assembly_cfg 不得保留未兑现的 nested 字段");

    // ---------------- 1. vmm::sched 测试 ----------------
    void test_sched() {
        using vmm::sched;
        // 编译期纯策略验证：无锁、无 IPI、无全局可变状态。
        constexpr unsigned single[]{4, 0, 0};
        constexpr auto p_single = sched::schedule_runtime(8, single, 1u, 0u, 0u);
        static_assert(p_single.count == 1u && p_single.wave[0] == 1u);
        static_assert(sched::valid_plan(p_single, 8, single, 1u));

        // 非法边界拒绝：0 宿主核、宽度超限、空掩码、掩码越界、非连续槽位、非零固定基址。
        constexpr unsigned bad_w[]{129, 0, 0};
        constexpr unsigned gap_w[]{1, 0, 1};
        constexpr unsigned bad_pin[]{1, 0, 0};
        static_assert(sched::schedule_runtime(0, single, 1u, 0u, 0u).count == 0u);
        static_assert(sched::schedule_runtime(4, bad_w, 1u, 0u, 0u).count == 0u);
        static_assert(sched::schedule_runtime(4, gap_w, 1u, 0u, 0u).count == 0u);
        static_assert(sched::schedule_runtime(4, single, 0u, 0u, 0u).count == 0u);
        static_assert(sched::schedule_runtime(4, single, 3u, 0u, 0u).count == 0u);
        static_assert(sched::schedule_runtime(4, single, 1u, 0u, 0u, bad_pin).count == 0u);

        // 多 VM 波次排程与轮转公平性验证。
        const unsigned w_multi[]{2, 2, 2};
        const auto p0 = sched::schedule(4, w_multi, 0b111u, 0b001u, 0u);
        const auto p1 = sched::schedule(4, w_multi, 0b111u, 0b001u, 1u);
        assert(p0.count == 2u && p1.count == 2u);
        assert(sched::valid_plan(p0, 4, w_multi, 0b111u));
        assert(sched::valid_plan(p1, 4, w_multi, 0b111u));
        // 轮转只交换波次顺序，不抖动 VM 亲和基址。
        assert(p0.wave[0] == p1.wave[1] && p0.wave[1] == p1.wave[0]);
        for (unsigned i = 0; i < sched::slots; ++i)
            assert(p0.base[i] == p1.base[i] && p0.cores[i] == p1.cores[i]);

        // 固定 home 核保护：槽位 0 扩容不得迁移固定槽位 2 的物理核。
        const unsigned resized[]{3, 1, 1};
        const unsigned homes[]{0, 1, 2};
        const auto pinned = sched::schedule(4, resized, 0b111u, 0b100u, 0u, homes);
        assert(pinned.count == 2u && pinned.base[2] == 2u && pinned.cores[2] == (1u << 2));
        assert(sched::valid_plan(pinned, 4, resized, 0b111u));

        // 越界 pinned_base 与非法宽度拒绝。
        const unsigned bad_homes[]{0, 1, 4};
        assert(sched::schedule(4, resized, 0b111u, 0b100u, 0u, bad_homes).count == 0u);
        const unsigned too_wide[]{3, 2, 1};
        assert(sched::schedule(2, too_wide, 0b111u, 0u, 0u).count == 0u);
        assert(sched::schedule(5, w_multi, 0b111u, 0u, 0u).count == 0u);
    }

    // ---------------- 2. vmm::quota 测试 ----------------
    struct fake_mem_backend {
        uint64_t next_hpa{UINT64_C(0x10000000)};
        uint64_t force_oversize{};
        bool fail_alloc{};
        vmm::free_rc free_mode{vmm::free_rc::ok};
        unsigned alloc_calls{};
        unsigned free_calls{};
    };

    bool fake_mem_alloc(void *raw, uint64_t vm_id, uint64_t sz, uint32_t, syle::hv_phys_ext &out) noexcept {
        assert(vm_id != 0u);
        auto &b = *static_cast<fake_mem_backend *>(raw);
        ++b.alloc_calls;
        if (b.fail_alloc)
            return false;
        const uint64_t actual = b.force_oversize ? b.force_oversize : sz;
        out = {b.next_hpa, actual, nullptr};
        b.next_hpa += actual;
        return true;
    }

    vmm::free_rc fake_mem_try_free(void *raw, uint64_t vm_id, const syle::hv_phys_ext &) noexcept {
        assert(vm_id != 0u);
        auto &b = *static_cast<fake_mem_backend *>(raw);
        ++b.free_calls;
        return b.free_mode;
    }

    void test_quota() {
        fake_mem_backend backend{};
        vmm::quota q{};
        constexpr vmm::mem_backend_ops ops{fake_mem_alloc, fake_mem_try_free};

        // 未绑定后端拒绝分配。
        vmm::mem_grant g1{};
        assert(!q.alloc(1u, 4096u, 0u, g1));
        assert(q.bind_backend(ops, &backend));

        // 全局预算与单 VM 预算配额控制。
        assert(!q.set_global_budget(123u));        // 非页对齐拒绝
        assert(q.set_global_budget(5u * 4096u));   // 全局上限 20 KiB
        assert(!q.set_vm_budget(0u, 4096u));       // vm_id == 0 拒绝
        assert(!q.set_vm_budget(1u, 100u));        // 非页对齐拒绝
        assert(q.set_vm_budget(1u, 3u * 4096u));   // VM 1 上限 12 KiB
        assert(q.global_budget() == 5u * 4096u);
        assert(q.vm_budget_limit(1u) == 3u * 4096u);
        assert(q.can_allocate(1u, 3u * 4096u));
        assert(!q.can_allocate(1u, 4u * 4096u));   // 超出 VM 1 配额

        assert(q.alloc(1u, 2u * 4096u, 0u, g1));
        assert(q.active_bytes(1u) == 2u * 4096u && q.used_bytes(0u) == 2u * 4096u);

        // 预算下调不可低于当前已用量。
        assert(!q.set_vm_budget(1u, 4096u));
        assert(!q.set_global_budget(4096u));

        // VM 1 再申请 2 页超单 VM 配额被拒绝（不触发后端分配）。
        vmm::mem_grant g_reject{};
        const unsigned calls_before = backend.alloc_calls;
        assert(!q.alloc(1u, 2u * 4096u, 0u, g_reject));
        assert(backend.alloc_calls == calls_before);

        // VM 2 申请 3 页恰好占满全局 5 页配额；再申请 1 页被全局配额拒绝。
        vmm::mem_grant g2{};
        assert(q.alloc(2u, 3u * 4096u, 0u, g2));
        assert(q.used_bytes(0u) == 5u * 4096u);
        assert(!q.alloc(2u, 4096u, 0u, g_reject));

        // 跨 VM 共享窗口授权与权限收敛校验。
        (void)q.policy(1u);
        const uint64_t ep1 = q.open_space(1u);
        const uint64_t ep2 = q.open_space(2u);
        assert(ep1 != 0u && ep2 != 0u);
        assert(q.open_space(1u) == 0u);                              // 同一属主不可重复绑定空间
        assert(q.authorize(1u, g1, 0x20000u, 3u, 6u));               // RW, WB
        assert(!q.authorize(1u, g1, 0x20000u, 3u, 6u));              // 不可重复授主窗口
        assert(!q.share(1u, g1, 1u, 0x40000u, 1u));                  // 不可共享给自己
        assert(!q.share(1u, g1, 2u, 0x40000u, 7u));                  // 共享不可扩权（RW -> RWX 拒绝）
        assert(q.share(1u, g1, 2u, 0x40000u, 1u));                   // 共享允许收敛权限（RO）
        assert(q.window_allows(ep1, 0x20000u, g1.ext.hpa, 4096u, 3u, 6u));
        assert(q.window_allows(ep2, 0x40000u, g1.ext.hpa, 4096u, 1u, 6u));
        assert(!q.window_allows(ep2, 0x40000u, g1.ext.hpa, 4096u, 2u, 6u));

        // 仍有授权窗口引用时拒绝释放 grant；跨 VM 共享接收方窗口活跃时 revoke_window 必须 fail-closed 拒绝。
        assert(!q.try_free(1u, g1));
        assert(!q.revoke_window(1u, g1, 0x20000u));
        assert(q.window_allows(ep1, 0x20000u, g1.ext.hpa, 4096u, 3u, 6u));
        q.close_space(ep2);
        assert(!q.try_free(1u, g1));  // 属主窗口仍在
        assert(!q.revoke_window(1u, g1, 0x21000u));  // GPA 不匹配拒绝
        assert(!q.revoke_window(2u, g1, 0x20000u));  // 非属主拒绝
        assert(q.revoke_window(1u, g1, 0x20000u));   // 跨 VM 共享已清除，单窗口撤销成功
        assert(!q.revoke_window(1u, g1, 0x20000u));  // 不可重复撤销
        assert(!q.window_allows(ep1, 0x20000u, g1.ext.hpa, 4096u, 3u, 6u));
        q.close_space(ep1);

        // 销毁隔离账本：retry -> quarantine_pending（仍占用配额）-> reap 释放后恢复配额。
        backend.free_mode = vmm::free_rc::retry;
        assert(!q.try_free(1u, g1));
        assert(q.has_retained(1u));
        assert(q.stats(1u).pending == 1u && q.stats(1u).locked == 0u);
        assert(q.retained_bytes(1u) == 2u * 4096u && q.used_bytes(0u) == 5u * 4096u);
        // 隔离内存未回收前仍受全局配额限制，防止 OOM 绕过。
        assert(!q.can_allocate(1u, 4096u));
        assert(!q.reap(1u));
        backend.free_mode = vmm::free_rc::ok;
        assert(q.reap(1u));
        assert(!q.has_retained(1u) && q.retained_bytes(1u) == 0u);
        assert(q.can_allocate(1u, 2u * 4096u));

        // 后端返回超额区间时 fail-closed 回滚，若回滚失败则进入隔离账本。
        backend.force_oversize = 4u * 4096u;
        backend.free_mode = vmm::free_rc::ok;
        assert(!q.alloc(1u, 4096u, 0u, g_reject));
        assert(!q.has_retained(1u));
        {
            // 永久 locked 隔离实例不可合法析构，使用静态生命周期存储验证其拒绝 reap 契约。
            alignas(vmm::quota) static std::byte locked_storage[sizeof(vmm::quota)]{};
            auto &q_locked = *::new (locked_storage) vmm::quota{};
            fake_mem_backend locked_backend{};
            locked_backend.force_oversize = 4u * 4096u;
            locked_backend.free_mode = vmm::free_rc::locked;
            assert(q_locked.bind_backend(ops, &locked_backend));
            assert(q_locked.set_global_budget(5u * 4096u));
            assert(q_locked.set_vm_budget(1u, 3u * 4096u));
            assert(!q_locked.alloc(1u, 4096u, 0u, g_reject));
            assert(q_locked.has_retained(1u) && q_locked.stats(1u).locked == 1u &&
                   q_locked.stats(1u).locked_bytes == 4u * 4096u);
            assert(!q_locked.reap(1u));  // locked 隔离账目不可被 reap 清除
        }
        backend.force_oversize = 0u;

        // 清理 VM 2 的 grant。
        backend.free_mode = vmm::free_rc::ok;
        assert(q.try_free(2u, g2));
        assert(q.active_count(2u) == 0u);

        // 回调解析型 hv_phys_ext：revoke_window 与 try_free 必须严格校验 same_backing（page_handle/page_ctx/page_at）。
        {
            struct resolver_ctx {
                uint64_t hpas[2]{UINT64_C(0x900000), UINT64_C(0x700000)};
            } rctx{};
            auto resolve_fn = [](const void *c, uint64_t handle, size_t idx, uint64_t &out_hpa) noexcept -> bool {
                if (!c || handle != 42u || idx >= 2u)
                    return false;
                out_hpa = static_cast<const resolver_ctx *>(c)->hpas[idx];
                return true;
            };
            vmm::quota rq{};
            const vmm::mem_backend_ops rops{
                [](void *raw, uint64_t, uint64_t sz, uint32_t, syle::hv_phys_ext &out) noexcept -> bool {
                    if (sz != 8192u)
                        return false;
                    out = {0u, sz, nullptr,
                           [](const void *c, uint64_t handle, size_t idx, uint64_t &out_hpa) noexcept -> bool {
                               if (!c || handle != 42u || idx >= 2u)
                                   return false;
                               out_hpa = static_cast<const resolver_ctx *>(c)->hpas[idx];
                               return true;
                           },
                           raw, 42u};
                    return true;
                },
                [](void *, uint64_t, const syle::hv_phys_ext &) noexcept -> vmm::free_rc { return vmm::free_rc::ok; },
            };
            assert(rq.bind_backend(rops, &rctx));
            vmm::mem_grant rg{};
            assert(rq.alloc(1u, 8192u, 0u, rg));
            const uint64_t ep = rq.open_space(1u);
            assert(ep != 0u);
            assert(rq.authorize(1u, rg, 0x30000u, 3u, 6u));
            assert(rq.window_allows(ep, 0x30000u, UINT64_C(0x900000), 4096u, 3u, 6u));
            assert(rq.window_allows(ep, 0x31000u, UINT64_C(0x700000), 4096u, 3u, 6u));
            // 伪造 page_handle / page_ctx / page_at 的 grant 描述必须被 revoke_window 拒绝。
            vmm::mem_grant forged = rg;
            forged.ext.page_handle = 99u;
            assert(!rq.revoke_window(1u, forged, 0x30000u));
            forged = rg;
            forged.ext.page_ctx = nullptr;
            assert(!rq.revoke_window(1u, forged, 0x30000u));
            forged = rg;
            forged.ext.page_at = resolve_fn;
            assert(!rq.revoke_window(1u, forged, 0x30000u));
            assert(rq.revoke_window(1u, rg, 0x30000u));
            rq.close_space(ep);
            assert(rq.try_free(1u, rg));
        }
    }

    // ---------------- 3. vmm::admit 测试 ----------------
    struct fake_dev_backend {
        bool fail_assign{};
        vmm::free_rc revoke_mode{vmm::free_rc::ok};
        uint16_t irqs{2u};
        unsigned assign_calls{};
        unsigned revoke_calls{};
    };

    bool fake_dev_assign(void *raw, uint64_t, uint16_t, uint8_t, uint16_t &irqs_out) noexcept {
        auto &b = *static_cast<fake_dev_backend *>(raw);
        ++b.assign_calls;
        if (b.fail_assign)
            return false;
        irqs_out = b.irqs;
        return true;
    }

    vmm::free_rc fake_dev_try_revoke(void *raw, uint64_t, uint16_t, uint8_t) noexcept {
        auto &b = *static_cast<fake_dev_backend *>(raw);
        ++b.revoke_calls;
        return b.revoke_mode;
    }

    bool fake_host_resv_probe(krnl::dev::pci::bdf loc) noexcept {
        return loc.bus == 0u && loc.dev == 9u && loc.fn == 0u;
    }

    void test_admit() {
        using vmm::admit;

        // 分类策略：对接 krnl::dev::pci::desc 与 host_resv 探针。
        krnl::dev::pci::desc nvme{};
        nvme.loc = {0u, 0u, 4u, 0u};
        nvme.cls = 0x010802u;
        nvme.hdr = 0u;
        nvme.has_msix = true;
        nvme.dma_ok = true;
        nvme.host_resv = false;
        assert(admit::classify_krnl_device(nvme, false, 0u, 16u, 0u, 48u, fake_host_resv_probe) ==
               admit::pci_owner::guest);
        assert(admit::classify_krnl_device(nvme, true, 0u, 16u, 0u, 48u, fake_host_resv_probe) ==
               admit::pci_owner::host_storage);

        // d.host_resv 标记直接过滤为 host_platform。
        krnl::dev::pci::desc rmrr_dev = nvme;
        rmrr_dev.host_resv = true;
        assert(admit::classify_krnl_device(rmrr_dev, false, 0u, 16u, 0u, 48u) == admit::pci_owner::host_platform);

        // host_resv_probe（模拟 krnl::dev::pci::host_resv）命中的设备同样过滤。
        krnl::dev::pci::desc probed_resv = nvme;
        probed_resv.loc = {0u, 0u, 9u, 0u};
        assert(admit::classify_krnl_device(probed_resv, false, 0u, 16u, 0u, 48u, fake_host_resv_probe) ==
               admit::pci_owner::host_platform);

        // 无 MSI / 无 DMA / 显示 / 桥接 / 容量上限拒绝。
        auto no_msi = nvme;
        no_msi.has_msix = false;
        assert(admit::classify_krnl_device(no_msi, false, 0u, 16u, 0u, 48u) == admit::pci_owner::no_msi);
        auto no_dma = nvme;
        no_dma.dma_ok = false;
        assert(admit::classify_krnl_device(no_dma, false, 0u, 16u, 0u, 48u) == admit::pci_owner::no_dma);
        assert(admit::classify_krnl_device(nvme, false, 16u, 16u, 0u, 48u) == admit::pci_owner::capacity);
        assert(admit::classify_krnl_device(nvme, false, 0u, 16u, 48u, 48u) == admit::pci_owner::irq_capacity);

        // 通过 reg_from_krnl 批量注册并验证：宿主机保留、启动控制器、无 MSI、无 DMA、显示设备、桥设备、
        // 非 Type-0 头、平台保留设备及容量/中断超限均被自动拒绝直通。
        admit dm{};
        fake_dev_backend backend{};
        assert(dm.bind_backend({fake_dev_assign, fake_dev_try_revoke}, &backend));

        krnl::dev::pci::desc inv[10]{};
        inv[0] = nvme;                         // 可直通 NVMe (00:04.0)
        inv[1] = probed_resv;                  // host_resv_probe 命中 (00:09.0)
        inv[2] = nvme;
        inv[2].loc = {0u, 0u, 5u, 0u};         // 启动盘控制器 (00:05.0)
        inv[3] = nvme;
        inv[3].loc = {0u, 0u, 6u, 0u};         // 无 MSI/MSI-X (00:06.0)
        inv[3].has_msi = false;
        inv[3].has_msix = false;
        inv[4] = nvme;
        inv[4].loc = {0u, 0u, 7u, 0u};         // 无 DMA 隔离能力 (00:07.0)
        inv[4].dma_ok = false;
        inv[5] = nvme;
        inv[5].loc = {0u, 0u, 8u, 0u};         // 显示设备 0x03 (00:08.0)
        inv[5].cls = 0x030000u;
        inv[6] = nvme;
        inv[6].loc = {0u, 0u, 10u, 0u};        // 桥设备 0x06 (00:0a.0)
        inv[6].cls = 0x060400u;
        inv[7] = nvme;
        inv[7].loc = {0u, 0u, 11u, 0u};        // 非 Type-0 头 (00:0b.0)
        inv[7].hdr = 1u;
        inv[8] = nvme;
        inv[8].loc = {0u, 0u, 12u, 0u};        // 平台设备 0x08 (00:0c.0)
        inv[8].cls = 0x080000u;
        inv[9] = nvme;
        inv[9].loc = {0u, 0u, 13u, 0u};        // 正常可直通设备，但受 max_devs=1 容量上限拦截 (00:0d.0)

        assert(dm.reg_from_krnl(inv, 10u, true, {0u, 0u, 5u, 0u}, fake_host_resv_probe, 1u, 48u));
        assert(dm.registered_count() == 10u);

        // 重复 BDF 注册必须原子拒绝。
        assert(!dm.reg_from_krnl(&inv[0], 1u, false, {}));
        assert(dm.registered_count() == 10u);

        // 仅 inv[0] 允许直通；其余 9 项均必须被 can_assign() 与 assign() 拒绝，且不触发后端回调。
        assert(dm.can_assign(1u, inv[0].loc.packed()));
        vmm::pt_grant grant{};
        for (unsigned i = 1u; i < 10u; ++i) {
            assert(!dm.can_assign(1u, inv[i].loc.packed()));
            assert(!dm.assign(1u, inv[i].loc.packed(), grant));
        }
        assert(backend.assign_calls == 0u);

        // 直接通过 reg() 传入缺少 kFlagMsi 或缺少 kFlagDma 的 dev_desc，同样必须被 can_assign()/assign() 强校验拒绝。
        const vmm::dev_desc direct_bad[3]{
            {0x0200u, 0u, 0x020000u, vmm::dev_desc::kFlagDma},  // 缺 kFlagMsi
            {0x0201u, 0u, 0x020000u, vmm::dev_desc::kFlagMsi},  // 缺 kFlagDma
            {0x0202u, 0u, 0x020000u, 0u},                       // 两者均缺
        };
        assert(dm.reg(direct_bad, 3u));
        for (const auto &bad : direct_bad) {
            assert(!dm.can_assign(1u, bad.bdf));
            assert(!dm.assign(1u, bad.bdf, grant));
        }
        assert(backend.assign_calls == 0u);

        assert(dm.assign(1u, inv[0].loc.packed(), grant));
        assert(grant.bdf == inv[0].loc.packed() && grant.irqs == 2u);

        // 中断配额超限校验（max_irqs=0 时即使满足 MSI/DMA 也被 reg_from_krnl 拒绝直通）。
        {
            admit dm_irq{};
            fake_dev_backend irq_backend{};
            assert(dm_irq.bind_backend({fake_dev_assign, fake_dev_try_revoke}, &irq_backend));
            assert(dm_irq.reg_from_krnl(&nvme, 1u, false, {}, nullptr, admit::kMaxGuestSlots, 0u));
            vmm::pt_grant g{};
            assert(!dm_irq.can_assign(1u, nvme.loc.packed()));
            assert(!dm_irq.assign(1u, nvme.loc.packed(), g));
            assert(irq_backend.assign_calls == 0u);
        }

        uint64_t owner = 0u;
        assert(dm.has_owner(inv[0].loc.packed(), owner) && owner == 1u);
        assert(!dm.assign(2u, inv[0].loc.packed(), grant));  // 已分配设备禁止重复授予其他 VM

        // 吊销隔离与 reap 恢复流程。
        backend.revoke_mode = vmm::free_rc::retry;
        assert(!dm.try_revoke(1u, grant));
        assert(dm.has_retained(1u) && dm.stats(1u).pending == 1u);
        assert(!dm.can_assign(2u, inv[0].loc.packed()));
        assert(!dm.reap(1u));
        backend.revoke_mode = vmm::free_rc::ok;
        assert(dm.reap(1u));
        assert(!dm.has_retained(1u) && dm.assigned_count(0u) == 0u);
        assert(!dm.has_owner(inv[0].loc.packed(), owner));

        // 再次分配后模拟 locked 永久隔离（永久隔离实例不可析构，使用静态存储期验证）。
        {
            alignas(admit) static std::byte locked_dm_storage[sizeof(admit)]{};
            auto &dm_locked = *::new (locked_dm_storage) admit{};
            fake_dev_backend locked_dev_backend{};
            assert(dm_locked.bind_backend({fake_dev_assign, fake_dev_try_revoke}, &locked_dev_backend));
            assert(dm_locked.reg_from_krnl(&inv[0], 1u, false, {}));
            assert(dm_locked.assign(2u, inv[0].loc.packed(), grant));
            locked_dev_backend.revoke_mode = vmm::free_rc::locked;
            assert(!dm_locked.try_revoke(2u, grant));
            assert(dm_locked.stats(2u).locked == 1u && !dm_locked.reap(2u));
            assert(dm_locked.has_retained(2u));
        }
    }

    // ---------------- 4. vmm::mgr 状态机与控制面测试 ----------------
    struct fake_vm_backend {
        vmm::mgr *owner{};
        int fail_prepare{};
        int fail_start{};
        int fail_stop{};
        int fail_release{};
        bool reenter_on_prepare{};
        int64_t reenter_rc{};
        unsigned prepares{};
        unsigned starts{};
        unsigned stops{};
        unsigned releases{};
        int console_rx{-SYLE_GUEST_EBUSY};
        int console_avail{8};
    };

    int fb_prepare(void *raw, uint64_t) {
        auto &b = *static_cast<fake_vm_backend *>(raw);
        ++b.prepares;
        if (b.reenter_on_prepare && b.owner)
            b.reenter_rc = b.owner->call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
        return b.fail_prepare;
    }

    int fb_start(void *raw) {
        auto &b = *static_cast<fake_vm_backend *>(raw);
        ++b.starts;
        return b.fail_start;
    }

    int fb_stop(void *raw) {
        auto &b = *static_cast<fake_vm_backend *>(raw);
        ++b.stops;
        return b.fail_stop;
    }

    int fb_release(void *raw) {
        auto &b = *static_cast<fake_vm_backend *>(raw);
        ++b.releases;
        return b.fail_release;
    }

    int fb_console_send(void *raw, uint8_t byte) {
        auto &b = *static_cast<fake_vm_backend *>(raw);
        if (b.console_rx >= 0)
            return -SYLE_GUEST_EBUSY;
        b.console_rx = byte;
        return 0;
    }

    int fb_console_recv(void *raw) {
        auto &b = *static_cast<fake_vm_backend *>(raw);
        if (b.console_rx < 0)
            return -SYLE_GUEST_EBUSY;
        const int v = b.console_rx;
        b.console_rx = -SYLE_GUEST_EBUSY;
        return v;
    }

    int fb_console_space(void *raw) {
        auto &b = *static_cast<fake_vm_backend *>(raw);
        return b.console_avail;
    }

    constexpr guest_backend kFakeBackend{
        fb_prepare,
        fb_start,
        fb_stop,
        fb_release,
        fb_console_send,
        fb_console_recv,
        fb_console_space,
    };

    void test_mgr_state_machine() {
        fake_vm_backend b{};
        // 使用显式 slot_policy（不依赖全局单例地址推断）测试代际上限与 boot_profile_only。
        const vmm::slot_policy policy{100u, 102u, true};
        vmm::mgr m(1u, policy);
        b.owner = &m;

        // 未初始化时拒绝 enable。
        assert(m.phase() == HV_INSTANCE_EMPTY && m.state() == SYLE_GUEST_EMPTY);
        assert(m.enable() == -SYLE_GUEST_ENOTSUP);

        assert(m.initialize(1u, &kFakeBackend, &b, nullptr, nullptr));
        assert(m.phase() == HV_INSTANCE_DISABLED);
        // 未 enable 时拒绝 CREATE。
        assert(m.call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE) == -SYLE_GUEST_ENOTSUP);
        assert(m.enable() == 0 && m.phase() == HV_INSTANCE_ENABLED);

        // 非法 owner、非法 profile（受 boot_profile_only 约束）、重入保护校验。
        assert(m.call(0u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE) == -SYLE_GUEST_EPERM);
        assert(m.call(2u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE) == -SYLE_GUEST_EPERM);
        assert(m.call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_NESTED_BOOT_PROFILE) == -SYLE_GUEST_EINVAL);

        // 完整公开生命周期状态机：EMPTY -> READY -> RUNNING -> STOPPED -> RUNNING -> POWERED_OFF -> RUNNING -> EMPTY。
        b.reenter_on_prepare = true;
        const int64_t h1 = m.call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
        assert(h1 == 101 && b.reenter_rc == -SYLE_GUEST_EBUSY);
        b.reenter_on_prepare = false;
        assert(m.state() == SYLE_GUEST_READY && m.handle() == 101u);

        // 非法状态转换校验。
        assert(m.call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE) == -SYLE_GUEST_EBUSY);
        assert(m.call(1u, SYLE_GUEST_STEP, static_cast<uint64_t>(h1), 0u) == -SYLE_GUEST_ESTATE);
        assert(m.call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(h1), 0u) == -SYLE_GUEST_ESTATE);
        assert(m.call(1u, SYLE_GUEST_CONSOLE_SPACE, static_cast<uint64_t>(h1), 0u) == -SYLE_GUEST_ESTATE);
        assert(m.call(1u, SYLE_GUEST_START, static_cast<uint64_t>(h1 + 1), 0u) == -SYLE_GUEST_ENOENT);

        // READY -> RUNNING。
        assert(m.call(1u, SYLE_GUEST_START, static_cast<uint64_t>(h1), 0u) == 0);
        assert(m.state() == SYLE_GUEST_RUNNING && m.guest_vm().running());
        assert(m.call(1u, SYLE_GUEST_START, static_cast<uint64_t>(h1), 0u) == -SYLE_GUEST_ESTATE);
        assert(m.call(1u, SYLE_GUEST_STEP, static_cast<uint64_t>(h1), 0u) == 0);
        assert(m.call(1u, SYLE_GUEST_CONSOLE_SPACE, static_cast<uint64_t>(h1), 0u) == 8);
        assert(m.call(1u, SYLE_GUEST_CONSOLE_SEND, static_cast<uint64_t>(h1), 0x41u) == 0);
        assert(m.call(1u, SYLE_GUEST_CONSOLE_RECV, static_cast<uint64_t>(h1), 0u) == 0x41);

        // RUNNING -> STOPPED（幂等 STOP）-> RUNNING。
        assert(m.call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(h1), 0u) == 0);
        assert(m.state() == SYLE_GUEST_STOPPED && !m.guest_vm().running());
        assert(m.call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(h1), 0u) == 0);
        assert(m.call(1u, SYLE_GUEST_STEP, static_cast<uint64_t>(h1), 0u) == -SYLE_GUEST_ESTATE);
        assert(m.call(1u, SYLE_GUEST_START, static_cast<uint64_t>(h1), 0u) == 0);
        assert(m.state() == SYLE_GUEST_RUNNING);

        // RUNNING -> POWERED_OFF -> RUNNING -> DESTROY -> EMPTY。
        b.fail_start = SYLE_GUEST_POWERED_OFF;
        assert(m.call(1u, SYLE_GUEST_STEP, static_cast<uint64_t>(h1), 0u) == SYLE_GUEST_POWERED_OFF);
        assert(m.state() == SYLE_GUEST_POWERED_OFF && m.powered_off() && !m.guest_vm().running());
        b.fail_start = 0;
        assert(m.call(1u, SYLE_GUEST_START, static_cast<uint64_t>(h1), 0u) == 0);
        assert(m.state() == SYLE_GUEST_RUNNING);

        // STOP 失败 -> QUARANTINED (stop_retry) -> 重试 STOP 恢复 STOPPED -> 可再次 START。
        b.fail_stop = 1;
        assert(m.call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(h1), 0u) == -SYLE_GUEST_EQUARANTINED);
        assert(m.state() == SYLE_GUEST_QUARANTINED);
        assert(m.call(1u, SYLE_GUEST_START, static_cast<uint64_t>(h1), 0u) == -SYLE_GUEST_EQUARANTINED);
        b.fail_stop = 0;
        assert(m.call(1u, SYLE_GUEST_STOP, static_cast<uint64_t>(h1), 0u) == 0);
        assert(m.state() == SYLE_GUEST_STOPPED);
        assert(m.call(1u, SYLE_GUEST_START, static_cast<uint64_t>(h1), 0u) == 0);

        // DMA-before-release 不变量：存在未释放/隔离直通设备时拒绝 DESTROY 与 disable。
        fake_dev_backend dev_b{};
        assert(m.bind_dev_backend({fake_dev_assign, fake_dev_try_revoke}, &dev_b));
        const vmm::dev_desc d{0x0020u, 0u, 0x010802u, vmm::dev_desc::kFlagMsi | vmm::dev_desc::kFlagDma};
        assert(m.register_pci_inventory(&d, 1u));
        vmm::pt_grant pt{};
        assert(m.assign_dev(1u, d.bdf, pt));
        assert(m.call(1u, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h1), 0u) == -SYLE_GUEST_EQUARANTINED);
        assert(b.releases == 0u);
        dev_b.revoke_mode = vmm::free_rc::retry;
        assert(!m.try_revoke_dev(1u, pt));
        assert(m.call(1u, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h1), 0u) == -SYLE_GUEST_EQUARANTINED);
        dev_b.revoke_mode = vmm::free_rc::ok;
        // 下一次 DESTROY 自动 reap 清理 pending 设备并进入 release。
        b.fail_release = 1;
        assert(m.call(1u, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h1), 0u) == -SYLE_GUEST_EQUARANTINED);
        assert(m.state() == SYLE_GUEST_QUARANTINED);
        b.fail_release = 0;
        assert(m.call(1u, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h1), 0u) == 0);
        assert(m.state() == SYLE_GUEST_EMPTY && m.handle() == 0u);

        // 槽位代际耗尽校验（generation_limit == 102：允许 101、102，拒绝第 3 次）。
        const int64_t h2 = m.call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
        assert(h2 == 102);
        assert(m.call(1u, SYLE_GUEST_DESTROY, static_cast<uint64_t>(h2), 0u) == 0);
        assert(m.call(1u, SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE) == -SYLE_GUEST_EEXHAUSTED);

        assert(m.exit_manager() == 0);
        assert(m.phase() == HV_INSTANCE_EMPTY);
        assert(m.exit_manager() == -SYLE_GUEST_EPERM);
    }

    void test_global_coordinator_multislot() {
        static vmm::mgr coord{};
        fake_vm_backend b0{}, b1{}, b2{};
        auto *s0 = coord.register_slot(0u, &kFakeBackend, &b0, nullptr, nullptr);
        auto *s1 = coord.register_slot(1u, &kFakeBackend, &b1, nullptr, nullptr);
        auto *s2 = coord.register_slot(2u, &kFakeBackend, &b2, nullptr, nullptr);
        assert(s0 && s1 && s2);
        assert(s0->vm_id() == 1u && s1->vm_id() == 2u && s2->vm_id() == 3u);
        assert(&s0->controller() == &coord && &s1->controller() == &coord && &s2->controller() == &coord);

        fake_mem_backend mem_b{};
        fake_dev_backend dev_b{};
        assert(coord.bind_mem_backend({fake_mem_alloc, fake_mem_try_free}, &mem_b));
        assert(coord.bind_dev_backend({fake_dev_assign, fake_dev_try_revoke}, &dev_b));
        assert(coord.set_global_budget(3u * 4096u));
        assert(s0->set_budget(2u * 4096u) && s1->set_budget(2u * 4096u));

        // 波次排程接口验证。
        const unsigned w[]{2u, 1u, 1u};
        const auto plan = vmm::mgr::plan_waves(4u, w, 0b111u, 0b001u, 0u);
        assert(plan.count == 1u && plan.wave[0] == 0b111u);

        // 全局预算 + 跨槽共享 + 跨槽 PCI 互斥 + 单槽排空隔离。
        vmm::mem_grant g0{}, g1{}, g2{};
        assert(s0->alloc_mem(2u * 4096u, 0u, g0));
        assert(s1->alloc_mem(4096u, 0u, g1));
        assert(!s2->alloc_mem(4096u, 0u, g2));

        const uint64_t sp0 = coord.open_mem_space(s0->vm_id());
        const uint64_t sp1 = coord.open_mem_space(s1->vm_id());
        assert(sp0 != 0u && sp1 != 0u);
        assert(s0->authorize_mem(g0, 0x10000u, 3u, 6u));
        assert(s0->share_mem(g0, s1->vm_id(), 0x20000u, 1u));
        assert(coord.mem_window_allows(sp1, 0x20000u, g0.ext.hpa, 4096u, 1u, 6u));
        assert(!coord.mem_window_allows(sp1, 0x20000u, g0.ext.hpa, 4096u, 2u, 6u));
        coord.close_mem_space(sp1);
        coord.close_mem_space(sp0);

        krnl::dev::pci::desc pci{};
        pci.loc = {0u, 0u, 8u, 0u};
        pci.cls = 0x010802u;
        pci.has_msix = true;
        pci.dma_ok = true;
        assert(coord.register_pci_from_krnl(&pci, 1u, false, {}));
        vmm::pt_grant pt0{}, pt1{};
        assert(s0->assign_dev(pci.loc.packed(), pt0));
        assert(!s1->assign_dev(pci.loc.packed(), pt1));

        assert(coord.group_enable() == 0);
        const int64_t h1 = coord.group_call(SYLE_GUEST_CREATE_SECONDARY, 0u, 1u);
        assert(h1 > 0);
        // 槽位 0 存在隔离态设备与内存时，销毁槽位 1 不应被阻塞，也不应误回收槽位 0。
        dev_b.revoke_mode = vmm::free_rc::retry;
        assert(!s0->try_revoke_dev(pt0) && s0->has_retained_devs());
        mem_b.free_mode = vmm::free_rc::retry;
        assert(!s0->try_free_mem(g0) && s0->has_retained_mem());
        mem_b.free_mode = vmm::free_rc::ok;
        assert(s1->try_free_mem(g1));
        assert(coord.group_call(SYLE_GUEST_DESTROY, static_cast<uint64_t>(h1), 0u) == 0);
        assert(s0->has_retained_devs() && s0->has_retained_mem());

        dev_b.revoke_mode = vmm::free_rc::ok;
        assert(coord.group_exit() == 0);
        assert(!s0->has_retained_devs() && !s0->has_retained_mem());
    }

    void test_pc_board() {
        // 1. compute_layout: 合法布局（仅低 RAM、MMIO 拆分低/高 RAM、4GiB 顶 ROM + 紧邻 NVRAM）与非法参数拒绝。
        syle::pc_mem_layout layout{};
        assert(syle::pc_board::compute_layout({4096u * 4u, 0u, 0u, 0u, 0u}, layout));
        assert(layout.low_ram_base == 0u && layout.low_ram_sz == 4096u * 4u);
        assert(layout.high_ram_base == 0u && layout.high_ram_sz == 0u && layout.fw_sz == 0u && layout.vars_sz == 0u);

        assert(syle::pc_board::compute_layout(
            {UINT64_C(0x50000000), UINT64_C(0x40000000), UINT64_C(0xc0000000), 8192u, 4096u}, layout));
        assert(layout.low_ram_sz == UINT64_C(0x40000000));
        assert(layout.high_ram_base == syle::pc_board::kTop4GiB && layout.high_ram_sz == UINT64_C(0x10000000));
        assert(layout.fw_gpa == syle::pc_board::kTop4GiB - 8192u && layout.fw_sz == 8192u);
        assert(layout.vars_gpa == layout.fw_gpa - 4096u && layout.vars_sz == 4096u);

        assert(!syle::pc_board::compute_layout({0u, 0u, 0u, 0u, 0u}, layout));
        assert(!syle::pc_board::compute_layout({4095u, 0u, 0u, 0u, 0u}, layout));
        assert(!syle::pc_board::compute_layout({4096u, 1u, 4096u, 0u, 0u}, layout));
        assert(!syle::pc_board::compute_layout({4096u, 4096u, 1u, 0u, 0u}, layout));
        assert(!syle::pc_board::compute_layout({4096u, 0u, 0u, 0u, 4096u}, layout));      // vars without fw
        assert(!syle::pc_board::compute_layout({4096u, 0u, 0u, 4095u, 0u}, layout));      // unaligned fw
        assert(!syle::pc_board::compute_layout({4096u, 0u, 0u, 4096u, 4095u}, layout));   // unaligned vars
        assert(!syle::pc_board::compute_layout({4096u, UINT64_MAX - 4095u, 8192u, 0u, 0u}, layout));  // mmio overflow
        assert(!syle::pc_board::compute_layout(
            {syle::pc_board::kTop4GiB, 0u, 0u, 4096u, 0u}, layout));  // low RAM overlaps ROM
        assert(!syle::pc_board::compute_layout(
            {syle::pc_board::kTop4GiB - 4096u, 0u, 0u, 4096u, 4096u}, layout));  // low RAM overlaps NVRAM
        assert(!syle::pc_board::compute_layout(
            {UINT64_C(0x300000), UINT64_C(0x200000), syle::pc_board::kTop4GiB - UINT64_C(0x201000), 4096u, 0u},
            layout));  // high RAM overlaps ROM

        // 2. load_image: 连续 hpa 与散列 pages 拷贝、边界/对齐校验及中途写入失败。
        struct copy_rec {
            unsigned calls{};
            unsigned fail_on{};
            uint64_t hpas[4]{};
            uint8_t tags[4]{};
        } rec{};
        auto writer = [](void *ctx, uint64_t hpa, const void *src, size_t len) noexcept -> bool {
            auto &r = *static_cast<copy_rec *>(ctx);
            if (!src || len != syle::pc_board::kPageSize)
                return false;
            ++r.calls;
            if (r.fail_on && r.calls == r.fail_on)
                return false;
            if (r.calls <= 4u) {
                r.hpas[r.calls - 1u] = hpa;
                r.tags[r.calls - 1u] = static_cast<const uint8_t *>(src)[0];
            }
            return true;
        };
        uint8_t img[8192]{};
        img[0] = 0x11u;
        img[4096] = 0x22u;

        // 连续 HPA 装载 2 页。
        syle::hv_phys_ext contig{UINT64_C(0x200000), sizeof(img), nullptr};
        assert(syle::pc_board::load_image(contig, img, sizeof(img), writer, &rec));
        assert(rec.calls == 2u && rec.hpas[0] == UINT64_C(0x200000) && rec.hpas[1] == UINT64_C(0x201000));
        assert(rec.tags[0] == 0x11u && rec.tags[1] == 0x22u);

        // 散列 pages 装载 2 页。
        rec = {};
        uint64_t scattered[2]{UINT64_C(0x500000), UINT64_C(0x300000)};
        syle::hv_phys_ext sg{0u, sizeof(img), scattered};
        assert(syle::pc_board::load_image(sg, img, sizeof(img), writer, &rec));
        assert(rec.calls == 2u && rec.hpas[0] == UINT64_C(0x500000) && rec.hpas[1] == UINT64_C(0x300000));
        assert(rec.tags[0] == 0x11u && rec.tags[1] == 0x22u);

        // 回调解析 page_at 装载 2 页（非连续物理页），并拒绝 pages && page_at 歧义或解析失败。
        rec = {};
        const uint64_t resolved_pages[2]{UINT64_C(0x800000), UINT64_C(0x400000)};
        auto page_resolver = [](const void *c, uint64_t handle, size_t idx, uint64_t &out_hpa) noexcept -> bool {
            if (!c || handle != 7u || idx >= 2u)
                return false;
            out_hpa = static_cast<const uint64_t *>(c)[idx];
            return true;
        };
        syle::hv_phys_ext cb_ext{0u, sizeof(img), nullptr, page_resolver, resolved_pages, 7u};
        assert(syle::pc_board::load_image(cb_ext, img, sizeof(img), writer, &rec));
        assert(rec.calls == 2u && rec.hpas[0] == UINT64_C(0x800000) && rec.hpas[1] == UINT64_C(0x400000));
        assert(rec.tags[0] == 0x11u && rec.tags[1] == 0x22u);
        syle::hv_phys_ext ambiguous_ext{0u, sizeof(img), scattered, page_resolver, resolved_pages, 7u};
        assert(!syle::pc_board::load_image(ambiguous_ext, img, sizeof(img), writer, &rec));
        syle::hv_phys_ext bad_handle_ext{0u, sizeof(img), nullptr, page_resolver, resolved_pages, 99u};
        assert(!syle::pc_board::load_image(bad_handle_ext, img, sizeof(img), writer, &rec));

        // 非法参数与中途失败。
        assert(!syle::pc_board::load_image(contig, nullptr, sizeof(img), writer, &rec));
        assert(!syle::pc_board::load_image(contig, img, 0u, writer, &rec));
        assert(!syle::pc_board::load_image(contig, img, sizeof(img), nullptr, &rec));
        assert(!syle::pc_board::load_image(contig, img, 4095u, writer, &rec));
        assert(!syle::pc_board::load_image({UINT64_C(0x200000), 4096u, nullptr}, img, sizeof(img), writer, &rec));
        assert(!syle::pc_board::load_image({0u, sizeof(img), nullptr}, img, sizeof(img), writer, &rec));
        assert(!syle::pc_board::load_image({UINT64_MAX - 4095u, sizeof(img), nullptr}, img, sizeof(img), writer, &rec));
        uint64_t bad_pages[2]{UINT64_C(0x500000), 0u};
        assert(!syle::pc_board::load_image({0u, sizeof(img), bad_pages}, img, sizeof(img), writer, &rec));
        rec = {};
        rec.fail_on = 2u;
        assert(!syle::pc_board::load_image(contig, img, sizeof(img), writer, &rec));
        assert(rec.calls == 2u);

        // 3. register_firmware / unregister_firmware: 对齐与边界校验、局部失败回滚、重复注销幂等与 fail-closed。
        {
            syle::bus b{};
            syle::pc_firmware_state st{};
            // 参数校验：未对齐、溢出、rom_size == 0 但 rom_base != 0 均拒绝且不污染总线。
            assert(!syle::pc_board::register_firmware(b, UINT64_C(0xfffff001), 4096u, st));
            assert(!syle::pc_board::register_firmware(b, UINT64_C(0xfffff000), 4095u, st));
            assert(!syle::pc_board::register_firmware(b, UINT64_MAX - 4095u, 8192u, st));
            assert(!syle::pc_board::register_firmware(b, UINT64_C(0xfffff000), 0u, st));
            assert(!st.active() && b.empty());

            // 局部失败回滚：TPM 冲突时自动回滚已注册的 port92 与 cpuhp。
            int blocker = 1;
            syle::dev_ops dummy{};
            dummy.mmio = [](void *, uint64_t, uint8_t, bool, uint64_t &) noexcept { return true; };
            assert(b.register_mmio(UINT64_C(0xfed40000), 1u, &blocker, &dummy));
            assert(!syle::pc_board::register_firmware(b, UINT64_C(0xfffff000), 4096u, st));
            assert(!st.active() && b.pio_count() == 0u && b.mmio_count() == 1u);
            assert(b.unregister_mmio(UINT64_C(0xfed40000), 1u, &blocker));
            assert(b.empty());

            // 正常注册（无 ROM）-> 重复注册拒绝 -> 注销 -> 重复注销幂等返回 true。
            assert(syle::pc_board::register_firmware(b, 0u, 0u, st));
            assert(st.active() && st.stubs_registered() && !st.rom_write_ignore_registered);
            assert(!syle::pc_board::register_firmware(b, 0u, 0u, st));
            assert(syle::pc_board::unregister_firmware(b, st));
            assert(!st.active() && st.rom_base == 0u && st.rom_size == 0u && b.empty());
            assert(syle::pc_board::unregister_firmware(b, st));  // 重复注销幂等
            assert(!st.active() && b.empty());

            // 正常注册（含 ROM）-> 外部移除某条路由导致 fail-closed 保留未注销项 -> 恢复后重试成功。
            assert(syle::pc_board::register_firmware(b, UINT64_C(0xfffff000), 4096u, st));
            assert(st.active() && st.stubs_registered() && st.rom_write_ignore_registered);
            assert(syle::vm_devices::unregister_cpuhp_absent(b));
            assert(!syle::pc_board::unregister_firmware(b, st));
            assert(st.active() && st.cpuhp_registered && !st.port92_registered && !st.tpm_registered &&
                   !st.rom_write_ignore_registered && st.rom_base == 0u && st.rom_size == 0u);
            assert(syle::vm_devices::register_cpuhp_absent(b));
            assert(syle::pc_board::unregister_firmware(b, st));
            assert(!st.active() && b.empty());
            assert(syle::pc_board::unregister_firmware(b, st));  // 重复注销幂等
        }
    }

    void test_vm_assembly() {
        assert(g_constinit_receipt.empty());
        fake_mem_backend mem_b{};
        fake_dev_backend dev_b{};
        vmm::quota mm{};
        vmm::admit dm{};
        constexpr vmm::mem_backend_ops mem_ops{fake_mem_alloc, fake_mem_try_free};
        constexpr vmm::dev_backend_ops dev_ops{fake_dev_assign, fake_dev_try_revoke};
        assert(mm.bind_backend(mem_ops, &mem_b));
        assert(dm.bind_backend(dev_ops, &dev_b));
        const vmm::dev_desc dev{0x0100u, 0, 0x020000u, vmm::dev_desc::kFlagMsi | vmm::dev_desc::kFlagDma};
        assert(dm.reg(&dev, 1));

        struct stub_mmu {
            vmm::quota *policy_mm{};
            uint64_t policy_epoch{};
            unsigned maps{}, unmaps{}, pubs{}, syncs{}, closes{};
            bool fail_pub{}, closed{}, published{}, failed{};
        } mmu{};
        constexpr syle::hv_mmu_ops mmu_ops{
            [](void *raw, uint64_t gpa, uint64_t hpa, uint64_t sz, uint8_t perm, uint8_t mtype, bool) noexcept {
                auto &m = *static_cast<stub_mmu *>(raw);
                if (m.policy_mm && !m.policy_mm->window_allows(m.policy_epoch, gpa, hpa, sz, perm, mtype))
                    return syle::hv_mmu_rc::denied;
                ++m.maps;
                return syle::hv_mmu_rc::ok;
            },
            [](void *raw, uint64_t, uint64_t) noexcept {
                ++static_cast<stub_mmu *>(raw)->unmaps;
                return syle::hv_mmu_rc::ok;
            },
            [](void *, uint64_t, uint64_t, uint8_t) noexcept {
                return syle::hv_mmu_rc::ok;
            },
            [](void *, uint64_t, uint64_t, uint8_t) noexcept {
                return syle::hv_mmu_rc::ok;
            },
            [](const void *, uint64_t, syle::hv_mmu_map &) noexcept {
                return syle::hv_mmu_rc::miss;
            },
            [](void *raw) noexcept {
                const auto &m = *static_cast<const stub_mmu *>(raw);
                return !m.closed && !m.failed;
            },
            [](void *raw) noexcept {
                ++static_cast<stub_mmu *>(raw)->syncs;
                return true;
            },
            [](void *raw) noexcept {
                auto &m = *static_cast<stub_mmu *>(raw);
                ++m.pubs;
                if (m.fail_pub)
                    return false;
                m.published = true;
                return true;
            },
            [](void *raw) noexcept {
                auto &m = *static_cast<stub_mmu *>(raw);
                ++m.closes;
                m.closed = true;
                return true;
            },
            [](const void *raw) noexcept {
                const auto &m = *static_cast<const stub_mmu *>(raw);
                return m.published && !m.closed && !m.failed;
            },
            [](const void *raw) noexcept {
                return static_cast<const stub_mmu *>(raw)->failed;
            },
            [](const void *raw) noexcept {
                return static_cast<const stub_mmu *>(raw)->closed;
            },
            [](const void *) noexcept {
                return UINT64_C(0x200000);
            },
        };

        struct phys_copy_log {
            unsigned calls{};
            unsigned fail_on_call{};
            uint64_t last_hpa{};
            uint8_t first_bytes[4]{};
        } copy_log{};
        auto fake_phys_write = [](void *raw, uint64_t hpa, const void *src, size_t len) noexcept -> bool {
            auto &log = *static_cast<phys_copy_log *>(raw);
            ++log.calls;
            if (log.fail_on_call && log.calls == log.fail_on_call)
                return false;
            if (!src || len != 4096u)
                return false;
            log.last_hpa = hpa;
            if (log.calls <= 4u)
                log.first_bytes[log.calls - 1u] = static_cast<const uint8_t *>(src)[0];
            return true;
        };

        struct busy_vdev {
            bool allow_close{};
            unsigned close_calls{};
        } vdev{};
        constexpr syle::dev_ops kBusyDevOps{
            .try_close = [](void *raw) noexcept -> bool {
                auto &d = *static_cast<busy_vdev *>(raw);
                ++d.close_calls;
                return d.allow_close;
            },
        };

        // 1. 绑定真实 quota::policy(vm_id) 空间策略，验证低/高 RAM + ROM + NVRAM 全链路装配、镜像拷贝与拆卸守卫。
        assert(static_cast<bool>(mm.policy(7u)));
        mmu.policy_mm = &mm;
        mmu.policy_epoch = mm.open_space(7u);
        assert(mmu.policy_epoch != 0u);
        syle::vm guest{};
        syle::domain::slat_view stage2(syle::hv_mmu(&mmu, &mmu_ops));
        int tag = 1;
        assert(guest.bind_memory(stage2, &tag));

        uint8_t fake_fw[4096]{};
        uint8_t fake_vars[4096]{};
        fake_fw[0] = 0xa5u;
        fake_vars[0] = 0x5au;
        const uint16_t bdfs[1]{0x0100u};
        vmm::assembly_cfg cfg{};
        cfg.ram_sz = UINT64_C(0x300000);
        cfg.mmio_base = UINT64_C(0x200000);
        cfg.mmio_sz = UINT64_C(0x100000);
        cfg.fw_img = fake_fw;
        cfg.fw_sz = sizeof(fake_fw);
        cfg.vars_img = fake_vars;
        cfg.vars_sz = sizeof(fake_vars);
        cfg.phys_write = fake_phys_write;
        cfg.phys_write_ctx = &copy_log;
        cfg.pci_pt = true;
        cfg.pt_bdfs = bdfs;
        cfg.pt_count = 1;

        vmm::assembly_receipt rec{};
        assert(vmm::vm_assembly::assemble(cfg, mm, dm, guest, 7u, rec));
        assert(!rec.empty() && rec.low_ram_sz == UINT64_C(0x200000) && rec.high_ram_base == UINT64_C(0x300000));
        assert(rec.high_ram_sz == UINT64_C(0x100000) && rec.fw_gpa == UINT64_C(0xfffff000));
        assert(rec.vars_gpa == UINT64_C(0xffffe000) && rec.vars_sz == sizeof(fake_vars));
        assert(copy_log.calls == 2u && copy_log.first_bytes[0] == 0xa5u && copy_log.first_bytes[1] == 0x5au);
        assert(rec.pt_assigned_count() == 1u && mm.active_count(7u) == 4u && dm.assigned_count(7u) == 1u);
        assert(vmm::vm_assembly::reset(guest) && mmu.syncs >= 1u);
        // 板级固件桩与 ROM 只读写忽略均已就位。
        uint64_t io_val = 0x1234u;
        assert(guest.devs().mmio(rec.fw_gpa, 4u, true, io_val));

        // 直通 DMA 未回收时，try_teardown() 必须阻断 Stage-2 关闭与物理内存释放（DMA-before-release）。
        assert(guest.devs().register_device(&vdev, &kBusyDevOps));
        dev_b.revoke_mode = vmm::free_rc::retry;
        assert(!vmm::vm_assembly::try_teardown(mm, dm, guest, rec));
        assert(!rec.empty() && vdev.close_calls == 1u && dm.has_retained(7u));
        assert(!mmu.closed && mmu.closes == 0u && mem_b.free_calls == 0u && mm.active_count(7u) == 4u);

        // 直通 DMA 回收后，即使非持有虚拟设备仍拒绝关闭，独立 Stage-2 关闭与物理内存配额返还仍应完成，
        // 同时保持 rec 非空（close_devs_on_teardown == true）且 try_teardown() 返回 false。
        dev_b.revoke_mode = vmm::free_rc::ok;
        assert(!vmm::vm_assembly::try_teardown(mm, dm, guest, rec));
        assert(!rec.empty() && rec.close_devs_on_teardown && vdev.close_calls == 2u);
        assert(!dm.has_retained(7u) && mmu.closed && mem_b.free_calls == 4u && mm.active_count(7u) == 0u &&
               !mm.has_retained(7u));

        // 虚拟设备恢复后重试完成总线清理并清空回执。
        vdev.allow_close = true;
        assert(vmm::vm_assembly::try_teardown(mm, dm, guest, rec));
        assert(rec.empty() && vdev.close_calls == 3u && mmu.closed && mem_b.free_calls == 4u &&
               mm.active_count(7u) == 0u && !mm.has_retained(7u));
        assert(guest.unbind_memory());
        mm.close_space(mmu.policy_epoch);

        // 2. 受 quota::policy 保护域的装配中途失败局部回滚：
        //    镜像拷贝失败与 Stage-2 pub() 失败均须完整 unmap -> revoke_window -> try_free 并归零计数。
        stub_mmu mmu2{};
        mmu2.policy_mm = &mm;
        mmu2.policy_epoch = mm.open_space(8u);
        assert(mmu2.policy_epoch != 0u);
        syle::vm guest2{};
        syle::domain::slat_view stage2_2(syle::hv_mmu(&mmu2, &mmu_ops));
        int tag2 = 2;
        assert(guest2.bind_memory(stage2_2, &tag2));

        // 2a. NVRAM 镜像拷贝阶段失败（第 2 次 phys_write 失败），低/高 RAM 与 ROM 已授权并映射。
        copy_log = {};
        copy_log.fail_on_call = 2u;
        vmm::assembly_receipt rec2{};
        assert(!vmm::vm_assembly::assemble(cfg, mm, dm, guest2, 8u, rec2));
        assert(rec2.empty() && mm.active_count(8u) == 0u && !mm.has_retained(8u));
        assert(dm.assigned_count(8u) == 0u && !dm.has_retained(8u));

        // 2b. Stage-2 pub() 阶段失败（全部 4 段、直通设备与固件桩均已注册）。
        copy_log = {};
        mmu2.fail_pub = true;
        assert(!vmm::vm_assembly::assemble(cfg, mm, dm, guest2, 8u, rec2));
        assert(rec2.empty() && mm.active_count(8u) == 0u && !mm.has_retained(8u));
        assert(dm.assigned_count(8u) == 0u && !dm.has_retained(8u));

        // 回滚后窗口与总线路由无残留，同 vm_id 可立即再次成功装配并干净拆卸。
        mmu2.fail_pub = false;
        assert(vmm::vm_assembly::assemble(cfg, mm, dm, guest2, 8u, rec2));
        assert(!rec2.empty() && mm.active_count(8u) == 4u);
        assert(vmm::vm_assembly::try_teardown(mm, dm, guest2, rec2));
        assert(rec2.empty() && mmu2.closed && mm.active_count(8u) == 0u && !mm.has_retained(8u));
        assert(guest2.unbind_memory());
        mm.close_space(mmu2.policy_epoch);

        // 3. pc_board 固件登记局部失败回滚 + 注销 fail-closed 与 VMM 回执清理完成条件一致。
        {
            syle::bus b{};
            syle::dev_ops blocker_ops{};
            blocker_ops.mmio = [](void *, uint64_t, uint8_t, bool, uint64_t &) noexcept { return true; };
            assert(b.register_mmio(UINT64_C(0xfffff000), 4096u, &tag, &blocker_ops));
            syle::pc_firmware_state fw_st{};
            assert(!syle::pc_board::register_firmware(b, UINT64_C(0xfffff000), 4096u, fw_st));
            assert(!fw_st.active());
            assert(b.pio_count() == 0u && b.mmio_count() == 1u);
            assert(b.unregister_mmio(UINT64_C(0xfffff000), 4096u, &tag));
            assert(b.empty());

            // 固件注销未完成时，try_teardown 必须 fail-closed 保留回执并阻断 Stage-2 关闭与物理内存释放。
            stub_mmu mmu3{};
            mmu3.policy_mm = &mm;
            mmu3.policy_epoch = mm.open_space(9u);
            assert(mmu3.policy_epoch != 0u);
            syle::vm guest3{};
            syle::domain::slat_view stage2_3(syle::hv_mmu(&mmu3, &mmu_ops));
            int tag3 = 3;
            assert(guest3.bind_memory(stage2_3, &tag3));
            copy_log = {};
            const unsigned frees_before = mem_b.free_calls;
            vmm::assembly_receipt rec3{};
            vmm::assembly_cfg cfg3 = cfg;
            cfg3.pci_pt = false;
            cfg3.pt_bdfs = nullptr;
            cfg3.pt_count = 0;
            assert(vmm::vm_assembly::assemble(cfg3, mm, dm, guest3, 9u, rec3));
            assert(rec3.firmware.stubs_registered() && rec3.firmware.rom_write_ignore_registered);
            // VM 侧关闭未完成前直接调用 try_release_quota 必须 fail-closed 拒绝且不释放任何配额。
            assert(!vmm::vm_assembly::try_release_quota(mm, rec3));
            assert(mem_b.free_calls == frees_before && mm.active_count(9u) == 4u && !rec3.empty());
            // 模拟外部移除 ROM 写忽略路由导致固件状态与总线不一致：
            // 非持有固件注销失败不阻断独立 Stage-2 vmem 关闭与配额返还，但阻断回执清零并要求重试。
            assert(syle::vm_devices::unregister_rom_write_ignore(guest3.devs(), rec3.fw_gpa, rec3.fw_sz));
            assert(!vmm::vm_assembly::try_close_vm(dm, guest3, rec3));
            assert(!rec3.empty() && rec3.firmware.active() && rec3.firmware.rom_write_ignore_registered);
            assert(rec3.close_devs_on_teardown && mmu3.closed && rec3.mem_unmapped());
            assert(mem_b.free_calls == frees_before && mm.active_count(9u) == 4u);
            // 独立配额返还完成后，物理内存已全部释放，但因固件/总线未闭合，回执保持非空。
            assert(vmm::vm_assembly::try_release_quota(mm, rec3));
            assert(!rec3.empty() && rec3.firmware.active() && rec3.close_devs_on_teardown);
            assert(mem_b.free_calls == frees_before + 4u && mm.active_count(9u) == 0u && !mm.has_retained(9u));
            // 恢复 ROM 写忽略路由后重试 try_close_vm -> try_release_quota，清空回执。
            assert(syle::vm_devices::register_rom_write_ignore(guest3.devs(), rec3.fw_gpa, rec3.fw_sz));
            assert(vmm::vm_assembly::try_close_vm(dm, guest3, rec3));
            assert(!rec3.empty() && !rec3.firmware.active() && !rec3.close_devs_on_teardown && mmu3.closed);
            assert(vmm::vm_assembly::try_release_quota(mm, rec3));
            assert(rec3.empty() && mem_b.free_calls == frees_before + 4u && mm.active_count(9u) == 0u &&
                   !mm.has_retained(9u));
            assert(guest3.unbind_memory());
            mm.close_space(mmu3.policy_epoch);
        }

        // 4. 回调解析型非连续页池全链路装配验收（pc_board::load_image + quota::revoke_window +
        //    分阶段隔离回收 + 独立容量归还复用 + 重复满容装配）。
        {
            struct pool_backend {
                enum : size_t { kCap = 8u, kMaxRec = 16u };
                struct grant_rec {
                    uint64_t handle{};
                    uint32_t slots[kCap]{};
                    size_t count{};
                    bool in_use{};
                    bool quarantined{};
                };
                uint8_t mem[kCap][4096]{};
                bool used[kCap]{};
                grant_rec recs[kMaxRec]{};
                uint64_t next_handle{1u};
                uint64_t blocked_handle{};

                size_t used_pages() const noexcept {
                    size_t n = 0;
                    for (bool u : used)
                        if (u)
                            ++n;
                    return n;
                }

                static bool resolve(const void *c, uint64_t h, size_t idx, uint64_t &out_hpa) noexcept {
                    const auto &p = *static_cast<const pool_backend *>(c);
                    for (const auto &r : p.recs) {
                        if (r.in_use && !r.quarantined && r.handle == h && idx < r.count) {
                            out_hpa = UINT64_C(0x40000000) + static_cast<uint64_t>(r.slots[idx]) * 4096u;
                            return true;
                        }
                    }
                    return false;
                }

                static bool alloc(void *raw, uint64_t, uint64_t sz, uint32_t, syle::hv_phys_ext &out) noexcept {
                    auto &p = *static_cast<pool_backend *>(raw);
                    const size_t pages = static_cast<size_t>(sz / 4096u);
                    if (!pages || p.used_pages() + pages > kCap)
                        return false;
                    grant_rec *dst = nullptr;
                    for (auto &r : p.recs) {
                        if (!r.in_use) {
                            dst = &r;
                            break;
                        }
                    }
                    if (!dst)
                        return false;
                    dst->handle = p.next_handle++;
                    dst->count = 0;
                    dst->in_use = true;
                    dst->quarantined = false;
                    for (size_t s = 0; s < kCap && dst->count < pages; ++s) {
                        if (!p.used[s]) {
                            p.used[s] = true;
                            std::memset(p.mem[s], 0, 4096u);
                            dst->slots[dst->count++] = static_cast<uint32_t>(s);
                        }
                    }
                    out = {0u, sz, nullptr, resolve, &p, dst->handle};
                    return true;
                }

                static vmm::free_rc try_free(void *raw, uint64_t, const syle::hv_phys_ext &ext) noexcept {
                    auto &p = *static_cast<pool_backend *>(raw);
                    for (auto &r : p.recs) {
                        if (!r.in_use || r.handle != ext.page_handle)
                            continue;
                        if (p.blocked_handle == r.handle) {
                            r.quarantined = true;
                            return vmm::free_rc::retry;
                        }
                        for (size_t i = 0; i < r.count; ++i)
                            p.used[r.slots[i]] = false;
                        r = {};
                        return vmm::free_rc::ok;
                    }
                    return vmm::free_rc::locked;
                }
            } pool{};

            vmm::quota pmm{};
            vmm::admit pdm{};
            assert(pmm.bind_backend({pool_backend::alloc, pool_backend::try_free}, &pool));
            assert(pmm.set_global_budget(pool_backend::kCap * 4096u));

            auto pool_write = [](void *ctx, uint64_t hpa, const void *src, size_t len) noexcept -> bool {
                auto &p = *static_cast<pool_backend *>(ctx);
                if (hpa < UINT64_C(0x40000000) || len != 4096u)
                    return false;
                const size_t slot = static_cast<size_t>((hpa - UINT64_C(0x40000000)) / 4096u);
                if (slot >= pool_backend::kCap || !p.used[slot])
                    return false;
                std::memcpy(p.mem[slot], src, len);
                return true;
            };

            uint8_t fw_data[4096]{};
            uint8_t vars_data[4096]{};
            fw_data[0] = 0x5Au;
            fw_data[4095] = 0xA5u;
            vars_data[0] = 0x3Cu;
            vars_data[4095] = 0xC3u;

            vmm::assembly_cfg pcfg{};
            pcfg.ram_sz = 4u * 4096u;       // 2 pages low + 2 pages high
            pcfg.mmio_base = 2u * 4096u;
            pcfg.mmio_sz = 4u * 4096u;
            pcfg.fw_img = fw_data;
            pcfg.fw_sz = sizeof(fw_data);
            pcfg.vars_img = vars_data;
            pcfg.vars_sz = sizeof(vars_data);
            pcfg.phys_write = pool_write;
            pcfg.phys_write_ctx = &pool;

            // 重复 3 轮完整装配 -> 镜像内容校验 -> 分阶段回收（第 1 轮注入单段隔离并验证独立容量复用）-> 满容复用。
            for (unsigned round = 0; round < 3u; ++round) {
                stub_mmu pmmu{};
                pmmu.policy_mm = &pmm;
                pmmu.policy_epoch = pmm.open_space(10u);
                assert(pmmu.policy_epoch != 0u);
                syle::vm pguest{};
                syle::domain::slat_view pstage2(syle::hv_mmu(&pmmu, &mmu_ops));
                int ptag = 10;
                assert(pguest.bind_memory(pstage2, &ptag));

                vmm::assembly_receipt prec{};
                assert(vmm::vm_assembly::assemble(pcfg, pmm, pdm, pguest, 10u, prec));
                assert(pool.used_pages() == 6u && pmm.active_count(10u) == 4u);

                // 校验 pc_board::load_image 经回调解析写入了正确的 ROM/NVRAM 字节。
                uint64_t fw_hpa = 0u, vars_hpa = 0u;
                assert(prec.fw_grant.ext.resolve_page(0u, fw_hpa));
                assert(prec.vars_grant.ext.resolve_page(0u, vars_hpa));
                const size_t fw_slot = static_cast<size_t>((fw_hpa - UINT64_C(0x40000000)) / 4096u);
                const size_t vars_slot = static_cast<size_t>((vars_hpa - UINT64_C(0x40000000)) / 4096u);
                assert(pool.mem[fw_slot][0] == 0x5Au && pool.mem[fw_slot][4095] == 0xA5u);
                assert(pool.mem[vars_slot][0] == 0x3Cu && pool.mem[vars_slot][4095] == 0xC3u);

                assert(vmm::vm_assembly::try_close_vm(pdm, pguest, prec));
                assert(pmmu.closed && prec.mem_unmapped());

                if (round == 0u) {
                    // 阻塞 fw_grant 释放：验证未回收项保有明确归属，其余 3 段（5 页）立即归还可被独立复用。
                    pool.blocked_handle = prec.fw_grant.ext.page_handle;
                    assert(!vmm::vm_assembly::try_release_quota(pmm, prec));
                    assert(pmm.has_retained(10u) && pmm.retained_bytes(10u) == 4096u && pool.used_pages() == 1u);
                    // 另一 VM 可立即复用全部剩余容量（kCap - 1 = 7 页）。
                    vmm::mem_grant peer_g{};
                    assert(pmm.alloc(11u, (pool_backend::kCap - 1u) * 4096u, 0u, peer_g));
                    assert(pool.used_pages() == pool_backend::kCap);
                    uint64_t peer_orig[pool_backend::kCap - 1u]{};
                    for (size_t i = 0; i < pool_backend::kCap - 1u; ++i)
                        assert(peer_g.ext.resolve_page(i, peer_orig[i]));
                    // 解除阻塞并 reap VM 10，同时验证 VM 11 活跃描述稳定性不受影响。
                    pool.blocked_handle = 0u;
                    assert(vmm::vm_assembly::try_release_quota(pmm, prec));
                    assert(prec.empty() && !pmm.has_retained(10u) && pool.used_pages() == pool_backend::kCap - 1u);
                    for (size_t i = 0; i < pool_backend::kCap - 1u; ++i) {
                        uint64_t cur = 0u;
                        assert(peer_g.ext.resolve_page(i, cur) && cur == peer_orig[i]);
                    }
                    assert(pmm.try_free(11u, peer_g));
                } else {
                    assert(vmm::vm_assembly::try_release_quota(pmm, prec));
                }

                assert(prec.empty() && pool.used_pages() == 0u && pmm.active_count(10u) == 0u && !pmm.has_retained(10u));
                assert(pguest.unbind_memory());
                pmm.close_space(pmmu.policy_epoch);
            }
            // 全部轮次结束后验证 100% 满容分配复用。
            vmm::mem_grant full_g{};
            assert(pmm.alloc(12u, pool_backend::kCap * 4096u, 0u, full_g));
            assert(pool.used_pages() == pool_backend::kCap);
            assert(pmm.try_free(12u, full_g) && pool.used_pages() == 0u);
        }
    }

    void test_group_register_service_concurrency() {
        static vmm::mgr coord{};
        struct svc_ctx {
            std::atomic<unsigned> drains{};
        } s0_ctx{}, ext_ctx{};

        static constexpr hv_instance_service kSvc{
            [](void *raw) -> int {
                ++static_cast<svc_ctx *>(raw)->drains;
                return 0;
            },
        };

        struct conc_backend {
            vmm::mgr *coord{};
            svc_ctx *ctx{};
            std::atomic<bool> in_start{};
            std::atomic<bool> release_start{};
            bool pause_start{};
            bool nested_reg_ok{};
            const void *nested_id{};
        } b0{&coord, &s0_ctx};

        static constexpr guest_backend kConcBackend{
            [](void *raw, uint64_t) -> int {
                auto &b = *static_cast<conc_backend *>(raw);
                b.nested_id = nullptr;
                b.nested_reg_ok = b.coord->group_register_service(&kSvc, b.ctx, &b.nested_id);
                return 0;
            },
            [](void *raw) -> int {
                auto &b = *static_cast<conc_backend *>(raw);
                if (b.pause_start) {
                    b.in_start.store(true, std::memory_order_release);
                    while (!b.release_start.load(std::memory_order_acquire))
                        std::this_thread::yield();
                }
                return 0;
            },
            [](void *) -> int { return 0; },
            [](void *) -> int { return 0; },
            [](void *, uint8_t) -> int { return -SYLE_GUEST_EBUSY; },
            [](void *) -> int { return -SYLE_GUEST_EBUSY; },
            [](void *) -> int { return 0; },
        };

        assert(coord.register_slot(0u, &kConcBackend, &b0, nullptr, nullptr));
        assert(coord.group_enable() == 0);

        // 1. SYLE_GUEST_CREATE -> prepare 期间的嵌套服务注册必须成功。
        const int64_t h0 = coord.group_call(SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
        assert(h0 > 0 && b0.nested_reg_ok && b0.nested_id != nullptr);

        // 2. 非 CREATE 的 group_call（如 START 持有 _group_lock 且 _preparing_slot == nullptr）期间，
        //    外部线程并发调用 group_register_service 必须经 _prepare_lock 安全拒绝，不得无锁竞态或死锁。
        b0.pause_start = true;
        int64_t start_rc = -1;
        std::thread starter([&] {
            start_rc = coord.group_call(SYLE_GUEST_START, static_cast<uint64_t>(h0), 0u);
        });
        while (!b0.in_start.load(std::memory_order_acquire))
            std::this_thread::yield();
        const void *ext_id = nullptr;
        assert(!coord.group_register_service(&kSvc, &s0_ctx, &ext_id));
        b0.release_start.store(true, std::memory_order_release);
        starter.join();
        assert(start_rc == 0);
        b0.pause_start = false;

        // 非持锁窗口下同签名幂等注册必须成功，异签名注册必须被拒绝。
        assert(coord.group_register_service(&kSvc, &s0_ctx, &ext_id) && ext_id == b0.nested_id);
        assert(!coord.group_register_service(&kSvc, &ext_ctx, &ext_id));
        assert(coord.group_call(SYLE_GUEST_STOP, static_cast<uint64_t>(h0), 0u) == 0);
        assert(coord.group_call(SYLE_GUEST_DESTROY, static_cast<uint64_t>(h0), 0u) == 0);

        // 3. 多线程压力测试：主线程循环 CREATE/START/STOP/DESTROY，工作线程高频并发调用 group_register_service。
        std::atomic<bool> worker_ready{false};
        std::atomic<bool> stop{false};
        std::atomic<unsigned> worker_ok{0u};
        std::thread worker([&] {
            worker_ready.store(true, std::memory_order_release);
            while (!stop.load(std::memory_order_acquire) ||
                   worker_ok.load(std::memory_order_relaxed) == 0u) {
                const void *id = nullptr;
                if (coord.group_register_service(&kSvc, &s0_ctx, &id)) {
                    assert(id != nullptr);
                    worker_ok.fetch_add(1u, std::memory_order_relaxed);
                } else {
                    std::this_thread::yield();
                }
            }
        });
        while (!worker_ready.load(std::memory_order_acquire))
            std::this_thread::yield();
        auto call_retry_busy = [&](uint64_t op, uint64_t h, uint64_t arg) -> int64_t {
            for (;;) {
                const int64_t rc = coord.group_call(op, h, arg);
                if (rc != -SYLE_GUEST_EBUSY)
                    return rc;
                std::this_thread::yield();
            }
        };
        for (unsigned i = 0; i < 64u; ++i) {
            b0.nested_reg_ok = false;
            const int64_t h = call_retry_busy(SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
            assert(h > 0 && b0.nested_reg_ok && b0.nested_id != nullptr);
            assert(call_retry_busy(SYLE_GUEST_START, static_cast<uint64_t>(h), 0u) == 0);
            assert(call_retry_busy(SYLE_GUEST_STOP, static_cast<uint64_t>(h), 0u) == 0);
            assert(call_retry_busy(SYLE_GUEST_DESTROY, static_cast<uint64_t>(h), 0u) == 0);
            std::this_thread::yield();
        }
        stop.store(true, std::memory_order_release);
        worker.join();
        assert(worker_ok.load(std::memory_order_relaxed) > 0u);
        assert(coord.group_exit() == 0);
    }

    void test_hv_c_abi() {
        fake_vm_backend b{};
        assert(hv_management_bind(&kFakeBackend, &b));
        assert(hv_disable() == 0);
        assert(hv_enable() == 0);
        const int64_t h = hv_management_call(SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE);
        assert(h > 0);
        assert(hv_management_call(SYLE_GUEST_START, static_cast<uint64_t>(h), 0u) == 0);
        b.fail_start = SYLE_GUEST_POWERED_OFF;
        assert(hv_management_call(SYLE_GUEST_STEP, static_cast<uint64_t>(h), 0u) == SYLE_GUEST_POWERED_OFF);
        assert(hv_management_powered_off());
        b.fail_start = 0;
        assert(hv_management_exit() == 0);
        assert(hv_management_call(SYLE_GUEST_CREATE, 0u, SYLE_GUEST_BOOT_PROFILE) == -SYLE_GUEST_EPERM);
    }

    void test_fail_closed_destructors() {
        auto expect_trap = [](auto &&fn) {
            std::fflush(nullptr);
            const pid_t pid = ::fork();
            assert(pid >= 0);
            if (pid == 0) {
                fn();
                ::_exit(0);
            }
            int st = 0;
            assert(::waitpid(pid, &st, 0) == pid);
            assert(WIFSIGNALED(st) && (WTERMSIG(st) == SIGILL || WTERMSIG(st) == SIGTRAP));
        };

        // 1. syle::bus: drained destruction succeeds; active route traps.
        syle::dev_ops dummy_pio_ops{};
        dummy_pio_ops.pio = [](void *, uint16_t, uint8_t, bool, uint64_t &) noexcept { return true; };
        {
            syle::bus b{};
            assert(b.register_pio(0x3f8u, 8u, nullptr, &dummy_pio_ops));
            assert(b.try_close_all());
        }
        expect_trap([&] {
            syle::bus b{};
            assert(b.register_pio(0x3f8u, 8u, nullptr, &dummy_pio_ops));
        });

        // 2. syle::vm: drained destruction succeeds; undrained _bus or _cpus[] traps.
        {
            syle::vm v{};
            assert(v.dev_bus().register_pio(0x3f8u, 8u, nullptr, &dummy_pio_ops));
            assert(v.dev_bus().try_close_all());
        }
        expect_trap([&] {
            syle::vm v{};
            assert(v.dev_bus().register_pio(0x3f8u, 8u, nullptr, &dummy_pio_ops));
        });
        expect_trap([] {
            syle::vp mock_hw{};
            syle::vm v{};
            assert(v.create_cpu(0u, mock_hw) != nullptr);
        });

        // 3. vmm::quota: drained succeeds; active grant or open space traps.
        expect_trap([] {
            fake_mem_backend b{};
            vmm::quota q{};
            assert(q.bind_backend({fake_mem_alloc, fake_mem_try_free}, &b));
            vmm::mem_grant g{};
            assert(q.alloc(1u, 4096u, 0u, g));
        });
        expect_trap([] {
            vmm::quota q{};
            assert(q.open_space(1u) != 0u);
        });

        // 4. vmm::admit: drained succeeds; assigned device traps.
        expect_trap([] {
            fake_dev_backend b{};
            vmm::admit dm{};
            assert(dm.bind_backend({fake_dev_assign, fake_dev_try_revoke}, &b));
            const vmm::dev_desc d{0x0100u, 0u, 0x020000u, vmm::dev_desc::kFlagMsi | vmm::dev_desc::kFlagDma};
            assert(dm.reg(&d, 1u));
            vmm::pt_grant g{};
            assert(dm.assign(1u, d.bdf, g));
        });

        // 5. vmm::assembly_receipt: exclusive ownership; empty succeeds; non-empty (including new fields) traps.
        static_assert(!std::is_copy_constructible_v<vmm::assembly_receipt>);
        static_assert(!std::is_copy_assignable_v<vmm::assembly_receipt>);
        static_assert(!std::is_move_constructible_v<vmm::assembly_receipt>);
        static_assert(!std::is_move_assignable_v<vmm::assembly_receipt>);
        {
            vmm::assembly_receipt r{};
            assert(r.empty());
        }
        expect_trap([] {
            vmm::assembly_receipt r{};
            r.vm_id = 1u;
            assert(!r.empty());
        });
        expect_trap([] {
            vmm::assembly_receipt r{};
            r.vars_authorized = true;
            assert(!r.empty());
        });
        expect_trap([] {
            vmm::assembly_receipt r{};
            r.firmware.rom_write_ignore_registered = true;
            assert(!r.empty());
        });
        expect_trap([] {
            vmm::assembly_receipt r{};
            r.close_devs_on_teardown = true;
            assert(!r.empty());
        });

        // 6. vmm::mgr: drained succeeds; active quota grant traps.
        {
            vmm::mgr m{};
            assert(m.phase() == HV_INSTANCE_EMPTY);
        }
        expect_trap([] {
            fake_mem_backend mb{};
            vmm::mgr m{};
            assert(m.bind_mem_backend({fake_mem_alloc, fake_mem_try_free}, &mb));
            vmm::mem_grant g{};
            assert(m.alloc_mem(1u, 4096u, 0u, g));
        });
    }

}  // namespace

int main() {
    test_sched();
    test_quota();
    test_admit();
    test_mgr_state_machine();
    test_global_coordinator_multislot();
    test_group_register_service_concurrency();
    test_pc_board();
    test_vm_assembly();
    test_hv_c_abi();
    test_fail_closed_destructors();
    std::puts("vmm_control_plane (sched + quota + admit + assembly + mgr + hv C ABI + dtors): PASS");
    return 0;
}
