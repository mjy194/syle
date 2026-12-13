#pragma once
#include <cstdint>

namespace syle::mach::detail {

    enum class memory_phase : uint8_t {
        empty,
        opening,
        ready,
        published,
        retained,
        closing,
        closed,
        failed,
        quarantined
    };

    struct memory_status {
            memory_phase phase;
            uint64_t generation;
            bool published;
            const void *provider;
            const void *machine;
    };

    struct physical_backing_ops {
            void *context;
            bool (*empty)(void *);
            bool (*ready)(void *);
            bool (*quarantined)(void *);
            bool (*release)(void *);
    };

    // Resident callbacks prove CPU/DMA consumers have relinquished this resource.
    struct memory_consumers {
            void *context;
            const void *machine;
            bool (*can_release)(void *);
            bool (*can_retain)(void *);
    };

    // Machine-layer physical backing lifecycle state machine (separate from hvmem Stage-2 ownership).
    class backing_lifecycle final {
        public:
            backing_lifecycle(const physical_backing_ops &backing, const memory_consumers &consumers) noexcept
                : _backing(backing), _consumers(consumers) {
                if (!backing.empty || !backing.ready || !backing.quarantined || !backing.release)
                    __builtin_trap();
            }

            ~backing_lifecycle() noexcept {
                if (!closed() || _published)
                    __builtin_trap();
            }

            backing_lifecycle(const backing_lifecycle &) = delete;
            backing_lifecycle &operator=(const backing_lifecycle &) = delete;

            bool bind_provider(const void *provider) noexcept {
                if (!provider || (_provider && _provider != provider))
                    return false;
                _provider = provider;
                return true;
            }

            bool can_release() const noexcept {
                return _provider &&
                       (!_published || (_consumers.can_release && _consumers.can_release(_consumers.context)));
            }

            bool can_retain() const noexcept {
                return _provider && (_consumers.can_retain && _consumers.can_retain(_consumers.context));
            }

            bool closed() const noexcept {
                return !_busy && (_phase == memory_phase::empty || _phase == memory_phase::closed) &&
                       _backing.empty(_backing.context);
            }

            bool can_reset(bool retained) const noexcept {
                return !_busy && (retained ? _phase == memory_phase::retained : closed());
            }

            bool open(bool (*prepare)(void *), void *context) noexcept {
                if (!prepare || !closed() || !_provider || _generation == UINT64_MAX)
                    return false;
                operation_guard operation(_busy);
                if (!operation)
                    return false;
                _phase = memory_phase::opening;
                ++_generation;
                if (!prepare(context)) {
                    // A provider may have released only a prefix during its own unwind.
                    // Retain the same backing and callbacks until close succeeds.
                    _phase = _backing.quarantined(_backing.context) ? memory_phase::quarantined : memory_phase::failed;
                    return false;
                }
                _phase = memory_phase::ready;
                return true;
            }

            bool publish() noexcept {
                operation_guard operation(_busy);
                if (!operation)
                    return false;
                if (_phase != memory_phase::ready && _phase != memory_phase::published)
                    return false;
                if (!_backing.ready(_backing.context) || _backing.quarantined(_backing.context))
                    return false;
                _published = true;
                _phase = memory_phase::published;
                return true;
            }

            bool try_close() noexcept {
                if (_busy)
                    return false;
                if (closed())
                    return true;
                operation_guard operation(_busy);
                if (!operation)
                    return false;
                if (_phase == memory_phase::opening || _phase == memory_phase::quarantined)
                    return false;
                if (!can_release())
                    return false;
                _phase = memory_phase::closing;
                if (!_backing.release(_backing.context)) {
                    _phase = _backing.quarantined(_backing.context) ? memory_phase::quarantined : memory_phase::failed;
                    return false;
                }
                _published = false;
                _phase = memory_phase::closed;
                return true;
            }

            bool retain() noexcept {
                operation_guard operation(_busy);
                if (!operation)
                    return false;
                if (_phase != memory_phase::published && _phase != memory_phase::retained)
                    return false;
                if (!_backing.ready(_backing.context) || _backing.quarantined(_backing.context) || !can_retain())
                    return false;
                _phase = memory_phase::retained;
                return true;
            }

            bool reinitialize(bool (*prepare)(void *), void *context) noexcept {
                operation_guard operation(_busy);
                if (!operation)
                    return false;
                if (!prepare || _phase != memory_phase::retained || _generation == UINT64_MAX || !can_retain())
                    return false;
                ++_generation;
                _phase = memory_phase::opening;
                if (!prepare(context)) {
                    _phase = _backing.quarantined(_backing.context) ? memory_phase::quarantined : memory_phase::failed;
                    return false;
                }
                // DMA mappings may intentionally remain owned across this path. Retain
                // the publication obligation even while no guest VMCS is attached.
                _phase = memory_phase::ready;
                return true;
            }

            memory_status query() const noexcept {
                return {_phase, _generation, _published, _provider, _consumers.machine};
            }

            bool published() const noexcept {
                return _published;
            }

            const void *provider() const noexcept {
                return _provider;
            }

            const void *machine() const noexcept {
                return _consumers.machine;
            }

        private:
            class operation_guard final {
                public:
                    explicit operation_guard(bool &busy) noexcept : _busy(busy), _entered(!busy) {
                        if (_entered)
                            _busy = true;
                    }

                    ~operation_guard() noexcept {
                        if (_entered)
                            _busy = false;
                    }

                    operation_guard(const operation_guard &) = delete;
                    operation_guard &operator=(const operation_guard &) = delete;

                    explicit operator bool() const noexcept {
                        return _entered;
                    }

                private:
                    bool &_busy;
                    bool _entered;
            };

            physical_backing_ops _backing{};
            memory_consumers _consumers{};
            const void *_provider{};
            bool _published{};
            memory_phase _phase{memory_phase::empty};
            uint64_t _generation{};
            bool _busy{};
    };

}  // namespace syle::mach::detail
