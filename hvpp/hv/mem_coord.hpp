#pragma once

namespace syle {
    struct memory_consumers {
            void *context;
            const void *machine;
            bool (*can_release)(void *);
            bool (*can_retain)(void *);
    };

    // Resident callbacks prove CPU/DMA consumers have relinquished this resource.
    class mem_coord final {
        public:
            explicit mem_coord(const memory_consumers &ops) noexcept : _ops(ops) {}

            ~mem_coord() noexcept;
            mem_coord(const mem_coord &) = delete;
            mem_coord &operator=(const mem_coord &) = delete;
            bool bind_provider(const void *) noexcept;
            bool can_release() const noexcept;
            bool can_retain() const noexcept;
            void publish() noexcept;
            void released() noexcept;

            bool published() const noexcept {
                return _published;
            }

            const void *provider() const noexcept {
                return _provider;
            }

            const void *machine() const noexcept {
                return _ops.machine;
            }

        private:
            memory_consumers _ops;
            const void *_provider{};
            bool _published{};
    };
}  // namespace syle
