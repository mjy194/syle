#pragma once

#include <stdint.h>

namespace syle {

    // Decoded RDMSR/WRMSR operand view. The caller supplies a verified VM exit and
    // guest CPL. This instruction profile uses 48-bit canonical addresses and an
    // unprefixed instruction; address width is not inferred from the host CPU.
    class msr_instruction {
        public:
            constexpr msr_instruction(uint64_t rax, uint64_t rcx, uint64_t rdx, uint64_t rip, unsigned cpl,
                                      uint64_t reason, unsigned length)
                : _value((uint64_t(uint32_t(rdx)) << 32) | uint32_t(rax)),
                  _rip(rip),
                  _reason(reason),
                  _index(uint32_t(rcx)),
                  _cpl(cpl),
                  _length(length) {}

            static constexpr bool canonical(uint64_t address) {
                return (address >> 47) == 0 || (address >> 47) == 0x1ffff;
            }

            constexpr bool valid() const {
                return _cpl == 0 && (_reason == 31 || _reason == 32) && _length == 2 && canonical(_rip) &&
                       _rip <= UINT64_MAX - 2 && canonical(_rip + 2);
            }

            constexpr bool writes() const {
                return _reason == 32;
            }

            constexpr uint32_t index() const {
                return _index;
            }

            constexpr uint64_t value() const {
                return _value;
            }

            constexpr uint64_t next_rip() const {
                return _rip + 2;
            }

        private:
            uint64_t _value, _rip, _reason;
            uint32_t _index;
            unsigned _cpl, _length;
    };

}  // namespace syle
