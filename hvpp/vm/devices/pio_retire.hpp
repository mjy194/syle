#ifndef SYLE_VM_DEVICES_PIO_RETIRE_HPP
#define SYLE_VM_DEVICES_PIO_RETIRE_HPP

#include <cstdint>

namespace syle::vm_devices {

    /* committed: RIP advanced, device state and AL (for IN) published.
     * rejected:  no hardware write occurred; device, GPRs and VMCS unchanged.
     * fatal:     RIP commit failed or failed_flag set; sticky failure, no resume. */
    enum class io_tx_status : int32_t {
        committed = 0,
        rejected = -1,
        fatal = -2,
    };

    struct pio_exit {
            uint64_t rip;
            uint64_t qualification;
            unsigned len;
            unsigned cpl;
            uint32_t reason;
    };

    struct pio_decoded {
            uint16_t port;
            bool write;
            bool immediate;
    };

    struct pio_scalar_decoded {
            uint16_t port;
            uint8_t width;
            bool write;
            bool immediate;
    };

    constexpr bool is_canonical(uint64_t x) noexcept {
        return (x >> 47) == 0 || (x >> 47) == 0x1ffff;
    }

    constexpr bool valid_rip_span(uint64_t rip, unsigned len) noexcept {
        return len > 0 && len <= 15 && rip <= UINT64_MAX - len && is_canonical(rip) && is_canonical(rip + len);
    }

    /* Decode an unprefixed CPL0 scalar byte IN/OUT exit (reason 30).
     * Leaves out unchanged on rejection. */
    inline bool decode_pio_byte(const pio_exit &ex, uint64_t rdx, bool allow_immediate, pio_decoded &out) noexcept {
        const uint64_t q_mask = allow_immediate ? 0xffff0048ULL : 0xffff0008ULL;
        if (ex.cpl != 0 || ex.reason != 30 || (ex.qualification & ~q_mask))
            return false;

        const bool immediate = (ex.qualification & 64) != 0;
        const bool write = (ex.qualification & 8) == 0;
        const unsigned expected_len = immediate ? 2u : 1u;
        const uint16_t port = static_cast<uint16_t>(ex.qualification >> 16);

        if (ex.len != expected_len || !valid_rip_span(ex.rip, ex.len))
            return false;
        if (!immediate && static_cast<uint16_t>(rdx) != port)
            return false;
        if (immediate && port > 255)
            return false;

        out = {port, write, immediate};
        return true;
    }

    /* Decode a CPL0 scalar IN/OUT exit (1/2/4 bytes, reason 30). */
    inline bool decode_pio_scalar(const pio_exit &ex, uint64_t rdx, pio_scalar_decoded &out) noexcept {
        if (ex.cpl != 0 || ex.reason != 30 || (ex.qualification & ~UINT64_C(0xffff004f)))
            return false;
        const unsigned size = static_cast<unsigned>(ex.qualification & 7u);
        if (size != 0u && size != 1u && size != 3u)
            return false;
        const uint8_t width = static_cast<uint8_t>(size + 1u);
        const bool immediate = (ex.qualification & 64u) != 0;
        const bool write = (ex.qualification & 8u) == 0;
        const uint16_t port = static_cast<uint16_t>(ex.qualification >> 16);
        if (!ex.len || ex.len > 15u || !valid_rip_span(ex.rip, ex.len))
            return false;
        if (!immediate && static_cast<uint16_t>(rdx) != port)
            return false;
        if (immediate && port > 255u)
            return false;
        out = {port, width, write, immediate};
        return true;
    }

    /* Emulate and retire one CPL0 byte IN/OUT: stage on a value copy of DevState,
     * advance guest RIP via commit_rip (the only fallible hardware write), then
     * publish the staged state and AL. Caller excludes reentry; stage_fn must have
     * no irreversible side effects. Fatal latches failed_flag and forbids resume. */
    template <typename DevState, typename StageFn, typename CommitRipFn>
    [[nodiscard]] io_tx_status retire_pio_byte(DevState &dev, bool &failed_flag, uint64_t &rax, uint64_t rdx,
                                               const pio_exit &ex, bool allow_immediate, StageFn &&stage_fn,
                                               CommitRipFn &&commit_rip) noexcept {
        if (failed_flag)
            return io_tx_status::rejected;

        pio_decoded req{};
        if (!decode_pio_byte(ex, rdx, allow_immediate, req)) {
            return io_tx_status::rejected;
        }

        DevState staged = dev;
        uint8_t val = static_cast<uint8_t>(rax);

        const bool staged_ok = stage_fn(staged, req, val);
        if (failed_flag)
            return io_tx_status::fatal;
        if (!staged_ok) {
            return io_tx_status::rejected;
        }
        if (!commit_rip(ex.rip + ex.len) || failed_flag) {
            failed_flag = true;
            return io_tx_status::fatal;
        }

        dev = staged;
        if (!req.write) {
            rax = (rax & ~0xffULL) | val;
        }
        return io_tx_status::committed;
    }

}  // namespace syle::vm_devices
#endif
