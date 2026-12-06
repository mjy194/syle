#ifndef SYLE_VM_BUS_HPP
#define SYLE_VM_BUS_HPP

#include <stdint.h>

namespace syle {

    class exit_dispatcher;
    class vcpu;
    class vm;

    namespace vm_detail {
        struct bus_binding;
    }

    /* A non-owning, synchronously bound VM device bus. No binding means no attached devices. */
    class bus final {
        public:
            bus() noexcept = default;
            bus(const bus &) = delete;
            bus &operator=(const bus &) = delete;

            [[nodiscard]] bool pio(uint16_t port, uint8_t w, bool wr, uint64_t &val) noexcept;
            [[nodiscard]] bool mmio(uint64_t gpa, uint8_t w, bool wr, uint64_t &val) noexcept;
            [[nodiscard]] bool pci_cfg(uint8_t dev, uint16_t off, uint8_t w, bool wr, uint64_t &val) noexcept;

            /* Peek at the next eligible IRQ. The vCPU owns acknowledgement and retirement. */
            bool poll_irq(uint8_t &vec, uint8_t &dest) noexcept;
            void tick(uint64_t now) noexcept;

        private:
            friend struct vm_detail::bus_binding;
            friend class vcpu;
            friend class vm;
            struct exit_request;
            void retire_device_exit(exit_request &) noexcept;
            exit_dispatcher *_exit_dispatch{};
            const vm_detail::bus_binding *_binding{};
    };

}  // namespace syle

#endif
