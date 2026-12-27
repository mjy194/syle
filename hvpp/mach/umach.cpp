#include "umach.hpp"

#include <cstddef>
#ifndef SYLE_KERNEL
#include "../vmm.hpp"
#endif

namespace syle::mach {

    bool umach::bind_bridge(bridge *b) noexcept {
        if (_configured || _assembled || faulted() || _tx.is_busy())
            return false;
        _bridge = b;
        return true;
    }

    bool umach::conf(const uconf &c) noexcept {
        if (_configured || faulted() || _tx.is_busy() || !c.valid())
            return false;
        _conf = c;
        _configured = true;
        return true;
    }

    bool umach::set_stor(stor s) noexcept {
        if (!_configured || faulted() || _tx.is_busy() || (s != stor::virtio && s != stor::nvme))
            return false;
        _conf.stor_mode = s;
        return true;
    }

    bool umach::setup() noexcept {
        return setup_ram(_conf.ram_sz);
    }

    bool umach::setup_ram(uint64_t bytes) noexcept {
        if (!_configured || _assembled || faulted() || _tx.is_busy() || !bytes)
            return false;
        detail::atomic_tx_guard guard(_tx);
        if (!guard.admitted())
            return false;
        if (_bridge) {
            if (!_bridge->assemble ||
                !_bridge->assemble(_bridge->ctx, bytes, _conf.vcpus, _conf.acpi_mode) || faulted())
                return false;
        }
        _conf.ram_sz = bytes;
        _assembled = true;
        guard.commit();
        return true;
    }

    bool umach::perform(op action) noexcept {
        if (faulted() || _tx.is_busy())
            return false;
        // Admission can fail before conf(). Only a configured machine can
        // enter assemble(), including attempts that leave partial ownership.
        if (!_configured)
            return !_assembled;
        if (!_bridge)
            return true;
        const auto fn = action == op::quiesce ? _bridge->quiesce_all : _bridge->flush_storage;
        if (!fn)
            return true;
        detail::atomic_tx_guard guard(_tx);
        if (!guard.admitted() || !fn(_bridge->ctx) || faulted())
            return false;
        guard.commit();
        return true;
    }

    bool umach::quiesce() noexcept { return perform(op::quiesce); }
    bool umach::flush() noexcept { return perform(op::flush); }

    bool umach::reap() noexcept {
        uint32_t expected = detail::atomic_tx_state::unlocked;
        if (!__atomic_compare_exchange_n(&_tx.owner_cpu, &expected, 0u, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return false;
        if (_bridge && _bridge->release_all && !_bridge->release_all(_bridge->ctx)) {
            _tx.latch_failed();
            __atomic_store_n(&_tx.owner_cpu, detail::atomic_tx_state::unlocked, __ATOMIC_RELEASE);
            return false;
        }
        _bridge = nullptr;
        _configured = false;
        _assembled = false;
        _conf = {};
        _tx.reset();
        return true;
    }

    bool umach::ready() const noexcept { return _assembled && !faulted(); }
    bool umach::faulted() const noexcept { return _tx.is_failed(); }
    const uconf &umach::cur_conf() const noexcept { return _conf; }

#ifndef SYLE_KERNEL
    namespace {
        constinit umach g_umach{};
        constinit bool g_installed{};

        struct console_queue {
            static constexpr size_t kRxCap = 16u;
            static constexpr size_t kTxCap = 64u;
            uint8_t rx[kRxCap]{};
            size_t rx_head{};
            size_t rx_count{};
            uint8_t tx[kTxCap]{};
            size_t tx_head{};
            size_t tx_count{};

            void reset() noexcept {
                rx_head = 0;
                rx_count = 0;
                tx_head = 0;
                tx_count = 0;
            }
        };

        constinit console_queue g_console{};

        int umach_prepare(void *, uint64_t) {
            if (g_umach.faulted())
                return 1;
            return g_umach.ready() ? 0 : 1;
        }

        int umach_start(void *) {
            return g_umach.ready() ? 0 : 1;
        }

        int umach_stop(void *) {
            if (g_umach.faulted())
                return 0;
            return (g_umach.quiesce() && g_umach.flush()) ? 0 : 1;
        }

        int umach_release(void *) {
            g_console.reset();
            return g_umach.reap() ? 0 : 1;
        }

        int umach_acquire(void *) { return 0; }
        int umach_release_res(void *) { return 0; }

        int umach_console_send(void *, uint8_t byte) {
            if (!g_umach.ready())
                return -SYLE_GUEST_EBUSY;
            if (g_console.rx_count >= console_queue::kRxCap)
                return -SYLE_GUEST_EBUSY;
            const size_t tail = (g_console.rx_head + g_console.rx_count) % console_queue::kRxCap;
            g_console.rx[tail] = byte;
            ++g_console.rx_count;
            return 0;
        }

        int umach_console_recv(void *) {
            if (g_console.tx_count == 0u)
                return -SYLE_GUEST_EBUSY;
            const uint8_t byte = g_console.tx[g_console.tx_head];
            g_console.tx_head = (g_console.tx_head + 1u) % console_queue::kTxCap;
            --g_console.tx_count;
            return static_cast<int>(byte);
        }

        int umach_console_space(void *) {
            return static_cast<int>(console_queue::kRxCap - g_console.rx_count);
        }
    }  // namespace

    bool install() noexcept {
        if (g_installed)
            return false;
        g_console.reset();
        constexpr guest_backend backend{
            umach_prepare,
            umach_start,
            umach_stop,
            umach_release,
            umach_console_send,
            umach_console_recv,
            umach_console_space,
        };
        constexpr hv_instance_resources resources{
            umach_acquire,
            umach_release_res,
        };
        if (!syle::register_machine(backend, &g_umach, resources, &g_umach))
            return false;
        g_installed = true;
        return true;
    }
#endif /* !SYLE_KERNEL */

}  // namespace syle::mach
