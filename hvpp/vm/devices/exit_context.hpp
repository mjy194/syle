#ifndef SYLE_VM_DEVICES_EXIT_CONTEXT_HPP
#define SYLE_VM_DEVICES_EXIT_CONTEXT_HPP

#include "../vm_profile.hpp"
#include "exit_context.h"

namespace syle::vm_devices {

    /* Project pure VM profile flags onto static device exit configuration. */
    inline void apply_profile(syle_dev_exit_static &cfg, const syle::vm_profile &profile) noexcept {
        cfg.smp = profile.smp;
        cfg.ps2 = profile.native_irq_policy;
        cfg.reset = profile.native_irq_policy;
        cfg.pit2 = profile.native_irq_policy;
        cfg.rtc = profile.native_irq_policy;
        cfg.passthrough = profile.pci_passthrough;
        cfg.ap_mmio.allow_nmi = profile.native_irq_policy;
    }

    /* Non-copyable, non-movable per-VM device exit routing context.
     * All operations require a live lvalue context to prevent dangling borrows. */
    class exit_context final {
        public:
            constexpr exit_context() noexcept = default;
            exit_context(const exit_context &) = delete;
            exit_context &operator=(const exit_context &) = delete;
            exit_context(exit_context &&) = delete;
            exit_context &operator=(exit_context &&) = delete;

            [[nodiscard]] bool init(const syle_dev_exit_static &cfg) & noexcept {
                return syle_dev_exit_context_init(&_ctx, &cfg);
            }
            bool init(const syle_dev_exit_static &) && = delete;

            void reset() & noexcept {
                syle_dev_exit_context_reset(&_ctx);
            }
            void reset() && = delete;

            [[nodiscard]] bool initialized() const noexcept {
                return _ctx.initialized;
            }

            [[nodiscard]] bool handle_imcr(uint64_t g[15], uint64_t rip, uint64_t qualification,
                                           unsigned len) const & noexcept {
                return syle_dev_exit_handle_imcr(&_ctx, g, rip, qualification, len);
            }
            bool handle_imcr(uint64_t[15], uint64_t, uint64_t, unsigned) const && = delete;

            [[nodiscard]] bool bsp_pio(const firmware_exit_frame &f, const syle_dev_exit_dynamic &dyn) const & noexcept {
                return syle_dev_exit_bsp_pio(&_ctx, &f, &dyn);
            }
            bool bsp_pio(const firmware_exit_frame &, const syle_dev_exit_dynamic &) const && = delete;

            [[nodiscard]] bool ap_pio(const cpu_instruction &i, const cpu_instruction_io &io,
                                      const syle_dev_exit_dynamic &dyn) const & noexcept {
                return syle_dev_exit_ap_pio(&_ctx, &i, &io, &dyn);
            }
            bool ap_pio(const cpu_instruction &, const cpu_instruction_io &,
                        const syle_dev_exit_dynamic &) const && = delete;

            [[nodiscard]] bool bsp_mmio(const firmware_exit_frame &f,
                                        const syle_dev_exit_dynamic &dyn) const & noexcept {
                return syle_dev_exit_bsp_mmio(&_ctx, &f, &dyn);
            }
            bool bsp_mmio(const firmware_exit_frame &, const syle_dev_exit_dynamic &) const && = delete;

            /* Returned struct syle_bus_ap_mmio borrows pointers owned by this context and dyn. */
            [[nodiscard]] struct syle_bus_ap_mmio ap_mmio_view(const syle_dev_exit_dynamic &dyn) const & noexcept {
                return syle_dev_exit_ap_mmio_view(&_ctx, &dyn);
            }
            struct syle_bus_ap_mmio ap_mmio_view(const syle_dev_exit_dynamic &) const && = delete;
            struct syle_bus_ap_mmio ap_mmio_view(const syle_dev_exit_dynamic &&) const & = delete;

            [[nodiscard]] bool ap_mmio(const syle_dev_exit_ap_mmio_dynamic &dyn) const & noexcept {
                return syle_dev_exit_ap_mmio(&_ctx, &dyn);
            }
            bool ap_mmio(const syle_dev_exit_ap_mmio_dynamic &) const && = delete;

            const syle_dev_exit_context &raw() const & noexcept {
                return _ctx;
            }
            const syle_dev_exit_context &raw() const && = delete;

        private:
            syle_dev_exit_context _ctx{};
    };

}  // namespace syle::vm_devices

#endif /* SYLE_VM_DEVICES_EXIT_CONTEXT_HPP */
