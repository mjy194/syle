#pragma once

#include <cstdint>

namespace syle {
    class bus;
    class vm;
    struct dev_ops;
    struct pt_device;

    /* Guest BAR topology owned by one VM. The platform supplies the already
     * admitted host BAR and its operations; it never registers bus routes or
     * chooses guest addresses. Management serializes this VM's lifecycle.
     * begin() claims the device even before its first BAR. Withdrawal retires
     * routes but retains the claim until finish() succeeds after platform cleanup.
     */
    class pt_bar_routes final {
        public:
            pt_bar_routes(const pt_bar_routes &) = delete;
            pt_bar_routes &operator=(const pt_bar_routes &) = delete;
            [[nodiscard]] bool begin(pt_device &, void *host, const dev_ops &) noexcept;
            [[nodiscard]] bool can_place(const pt_device &, unsigned bar, uint64_t size, bool wide) noexcept;
            [[nodiscard]] bool expose(pt_device &, unsigned bar, uint64_t host_base, uint64_t size, uint32_t flags,
                                      bool wide) noexcept;
            [[nodiscard]] bool withdraw(pt_device &) noexcept;
            [[nodiscard]] bool finish(pt_device &, bool rewind_uncommitted) noexcept;
            [[nodiscard]] bool reset_if_empty() noexcept;
            [[nodiscard]] bool empty() const noexcept;

        private:
            friend class vm;

            explicit constexpr pt_bar_routes(bus &target) noexcept : _bus(target) {}

            struct interval {
                    uint64_t base{};
                    uint64_t size{};
            };

            struct binding {
                    pt_device *device{};
                    void *host{};
                    const dev_ops *ops{};
                    interval bars[6]{};
                    bool withdrawn{};
            };

            [[nodiscard]] binding *find(const pt_device &) noexcept;
            [[nodiscard]] bool verify_routes(const binding &, bool detach) noexcept;
            [[nodiscard]] uint64_t proposed_base(const pt_device &, unsigned, uint64_t, bool) noexcept;
            static constexpr uint64_t kBase = UINT64_C(0xe0000000), kLimit = UINT64_C(0xf0000000);
            bus &_bus;
            binding _devices[16]{};
    };
}  // namespace syle
