#ifndef SYLE_VMM_ADMIT_HPP
#define SYLE_VMM_ADMIT_HPP

#include <stddef.h>
#include <stdint.h>

#include <krnl/dev.hpp>

#include "quota.hpp"

namespace vmm {

    struct dev_desc {
        static constexpr uint32_t kFlagBoot = UINT32_C(1) << 0;
        static constexpr uint32_t kFlagMsi = UINT32_C(1) << 1;
        static constexpr uint32_t kFlagDma = UINT32_C(1) << 2;
        static constexpr uint32_t kFlagHostReserved = UINT32_C(1) << 3;

        uint16_t bdf{};
        uint8_t hdr_type{};
        uint32_t cls{};
        uint32_t flags{};
    };

    struct pt_grant {
        uint16_t bdf{};
        uint8_t gslot{};
        uint16_t irqs{};
    };

    struct dev_backend_ops {
        bool (*assign)(void *ctx, uint64_t vm_id, uint16_t bdf, uint8_t gslot, uint16_t &irqs_out) noexcept {};
        free_rc (*try_revoke)(void *ctx, uint64_t vm_id, uint16_t bdf, uint8_t gslot) noexcept {};
    };

    // VMM 内部纯策略设备直通准入与所有权/吊销隔离引擎（纯策略化替代 devmgr）。
    // 通过 include/krnl/dev.hpp 公共接口对接宿主机保留设备过滤（host_resv 等），不复制 PCI 驱动层。
    class admit final {
        public:
            static constexpr size_t kMaxDevs = 32;
            static constexpr uint8_t kMaxGuestSlots = 16;
            static constexpr unsigned kDefaultMaxIrqs = 48u;

            enum class pci_owner : uint8_t {
                guest = 0,
                host_storage = 1,
                host_bridge = 2,
                display = 3,
                host_platform = 4,
                no_msi = 5,
                capacity = 6,
                irq_capacity = 7,
                no_dma = 8,
            };

            struct pci_candidate {
                uint8_t bus{};
                uint8_t dev{};
                uint8_t fn{};
                uint8_t header_type{};
                uint32_t class_code{};
                bool is_host_boot_controller{};
                bool has_msi_or_msix{};
                bool dma_supported{};
            };

            struct pci_inv_entry {
                uint16_t bdf{};
                uint32_t class_revision{};
                uint32_t flags{};
            };

            using pci_visit_fn = void (*)(unsigned index, bool is_host_boot, void *ctx);
            using host_resv_fn = bool (*)(krnl::dev::pci::bdf loc) noexcept;

            constexpr admit() noexcept = default;
            ~admit() noexcept {
                if (_busy || assigned_count(0) != 0u || has_retained(0))
                    __builtin_trap();
            }
            admit(const admit &) = delete;
            admit &operator=(const admit &) = delete;
            admit(admit &&) = delete;
            admit &operator=(admit &&) = delete;

            // 纯 PCI 直通分类与扫描策略（单一事实来源）。
            [[nodiscard]] static constexpr bool is_nvme(uint32_t class_code) noexcept {
                return class_code == 0x010802u;
            }

            [[nodiscard]] static constexpr bool is_xhci(uint32_t class_code) noexcept {
                return class_code == 0x0c0330u;
            }

            // 优先扫描轮次仅决定访问顺序，不直接授予设备或预留资源。
            [[nodiscard]] static constexpr unsigned scan_pass(uint32_t class_code,
                                                              bool is_host_boot_controller) noexcept {
                return is_nvme(class_code) && !is_host_boot_controller ? 0u : 1u;
            }

            [[nodiscard]] static constexpr bool is_boot_bdf(bool has_boot, uint8_t boot_bus, uint8_t boot_dev,
                                                            uint8_t boot_fn, uint16_t bdf) noexcept {
                return has_boot && (bdf >> 8u) == boot_bus && ((bdf >> 3u) & 31u) == boot_dev &&
                       (bdf & 7u) == boot_fn;
            }

            [[nodiscard]] static constexpr bool is_admissible_desc(const dev_desc &d) noexcept {
                constexpr uint32_t kRequired = dev_desc::kFlagMsi | dev_desc::kFlagDma;
                constexpr uint32_t kForbidden = dev_desc::kFlagHostReserved | dev_desc::kFlagBoot;
                return (d.flags & kForbidden) == 0u && (d.flags & kRequired) == kRequired;
            }

            [[nodiscard]] static constexpr dev_desc from_krnl_desc(const krnl::dev::pci::desc &d,
                                                                   bool is_boot = false,
                                                                   bool force_host_resv = false) noexcept {
                uint32_t flags = 0u;
                if (is_boot)
                    flags |= dev_desc::kFlagBoot;
                if (d.has_msi || d.has_msix)
                    flags |= dev_desc::kFlagMsi;
                if (d.dma_ok)
                    flags |= dev_desc::kFlagDma;
                if (d.host_resv || force_host_resv)
                    flags |= dev_desc::kFlagHostReserved;
                return {d.loc.packed(), d.hdr, d.cls, flags};
            }

            [[nodiscard]] static constexpr pci_candidate candidate_from_krnl_desc(const krnl::dev::pci::desc &d,
                                                                                  bool is_boot = false) noexcept {
                return {
                    d.loc.bus,
                    d.loc.dev,
                    d.loc.fn,
                    d.hdr,
                    d.cls,
                    is_boot,
                    d.has_msi || d.has_msix,
                    d.dma_ok,
                };
            }

            [[nodiscard]] static pci_owner classify_device(const pci_candidate &cand, unsigned assigned_count,
                                                           unsigned max_devs, unsigned irqs_used,
                                                           unsigned max_irqs) noexcept;
            // 对接 krnl::dev::pci::desc 与宿主机保留设备探针（如 krnl::dev::pci::host_resv）。
            [[nodiscard]] static pci_owner classify_krnl_device(const krnl::dev::pci::desc &d, bool is_boot,
                                                                unsigned assigned_count, unsigned max_devs,
                                                                unsigned irqs_used, unsigned max_irqs,
                                                                host_resv_fn host_resv_probe = nullptr) noexcept;
            [[nodiscard]] static const char *owner_reason(pci_owner owner) noexcept;
            [[nodiscard]] static unsigned guest_slot(unsigned index) noexcept;
            static void run_discovery_passes(const pci_inv_entry *entries, unsigned count, uint32_t skip_flags_mask,
                                             bool has_boot, uint8_t boot_bus, uint8_t boot_dev, uint8_t boot_fn,
                                             pci_visit_fn visit, void *ctx) noexcept;

            [[nodiscard]] bool bind_backend(const dev_backend_ops &ops, void *ctx) noexcept;

            // 原子注册宿主机 PCI 清单（重复 BDF 或超容时整体拒绝且不修改状态）。
            [[nodiscard]] bool reg(const dev_desc *devs, unsigned cnt) noexcept;
            // 直接从 krnl::dev::pci::desc 列表按完整直通准入策略分类并注册（可选接入 krnl::dev::pci::host_resv）。
            [[nodiscard]] bool reg_from_krnl(const krnl::dev::pci::desc *descs, unsigned cnt, bool has_boot,
                                             krnl::dev::pci::bdf boot_bdf,
                                             host_resv_fn host_resv_probe = nullptr,
                                             unsigned max_devs = kMaxGuestSlots,
                                             unsigned max_irqs = kDefaultMaxIrqs) noexcept;

            [[nodiscard]] bool can_assign(uint64_t vm_id, uint16_t bdf) const noexcept;
            [[nodiscard]] bool has_owner(uint16_t bdf, uint64_t &vm_id_out) const noexcept;
            [[nodiscard]] bool assign(uint64_t vm_id, uint16_t bdf, pt_grant &out) noexcept;
            [[nodiscard]] bool try_revoke(uint64_t vm_id, pt_grant &g) noexcept;

            // 重试吊销指定 vm_id（或 vm_id == 0 时全部 VM）的 quarantine_pending 设备。
            [[nodiscard]] bool reap(uint64_t vm_id) noexcept {
                if (_busy || !_ops.try_revoke)
                    return !has_retained(vm_id);
                _busy = true;
                bool clean = true;
                for (size_t i = 0; i < _count; ++i) {
                    auto &d = _devs[i];
                    if (vm_id != 0 && d.vm_id != vm_id)
                        continue;
                    if (d.state == dev_state::quarantine_pending) {
                        const free_rc rc = _ops.try_revoke(_ctx, d.vm_id, d.desc.bdf, d.gslot);
                        if (rc == free_rc::ok) {
                            d.state = dev_state::available;
                            d.vm_id = 0;
                            d.gslot = 0;
                            d.irqs = 0;
                        } else if (rc == free_rc::locked) {
                            d.state = dev_state::quarantine_locked;
                            clean = false;
                        } else {
                            clean = false;
                        }
                    } else if (d.state == dev_state::quarantine_locked) {
                        clean = false;
                    }
                }
                _busy = false;
                return clean;
            }

            [[nodiscard]] q_stats stats(uint64_t vm_id = 0) const noexcept {
                q_stats st{};
                for (size_t i = 0; i < _count; ++i) {
                    const auto &d = _devs[i];
                    if (vm_id != 0 && d.vm_id != vm_id)
                        continue;
                    if (d.state == dev_state::quarantine_pending)
                        ++st.pending;
                    else if (d.state == dev_state::quarantine_locked)
                        ++st.locked;
                }
                return st;
            }

            [[nodiscard]] size_t registered_count() const noexcept {
                return _count;
            }

            [[nodiscard]] size_t assigned_count(uint64_t vm_id = 0) const noexcept {
                size_t n = 0;
                for (size_t i = 0; i < _count; ++i) {
                    if (_devs[i].state == dev_state::assigned && (vm_id == 0 || _devs[i].vm_id == vm_id))
                        ++n;
                }
                return n;
            }

            [[nodiscard]] bool has_retained(uint64_t vm_id = 0) const noexcept {
                for (size_t i = 0; i < _count; ++i) {
                    const auto &d = _devs[i];
                    if (vm_id != 0 && d.vm_id != vm_id)
                        continue;
                    if (d.state == dev_state::quarantine_pending || d.state == dev_state::quarantine_locked)
                        return true;
                }
                return false;
            }

        private:
            enum class dev_state : uint8_t {
                available = 0,
                assigned = 1,
                quarantine_pending = 2,
                quarantine_locked = 3,
            };

            struct dev_slot {
                dev_desc desc{};
                dev_state state{dev_state::available};
                uint64_t vm_id{};
                uint8_t gslot{};
                uint16_t irqs{};
            };

            dev_backend_ops _ops{};
            void *_ctx{};
            size_t _count{};
            bool _busy{};
            dev_slot _devs[kMaxDevs]{};
    };

}  // namespace vmm

#endif /* SYLE_VMM_ADMIT_HPP */
