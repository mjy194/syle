#ifndef SYLE_VM_BUS_HPP
#define SYLE_VM_BUS_HPP

#include <stdint.h>

namespace syle {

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
            const vm_detail::bus_binding *_binding{};
    };

}  // namespace syle

#endif
