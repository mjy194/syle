#ifndef SYLE_KRNL_HOST_I8042_POLICY_HPP
#define SYLE_KRNL_HOST_I8042_POLICY_HPP

#include <stdint.h>

namespace krnl::io::detail {

    template <class ReadStatus, class WritePort>
    bool i8042_write_when_ready(uint16_t port, uint8_t value, ReadStatus &&read_status,
                                WritePort &&write_port) noexcept {
        for (unsigned attempt = 0u; attempt < 100000u; ++attempt) {
            if ((read_status() & 2u) == 0u) {
                write_port(port, value);
                return true;
            }
            __asm__ volatile("pause");
        }
        return false;
    }

}  // namespace krnl::io::detail

#endif /* SYLE_KRNL_HOST_I8042_POLICY_HPP */
