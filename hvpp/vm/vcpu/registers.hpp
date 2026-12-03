#pragma once
#include "registers.h"
namespace syle {
// A view over the authoritative software GPR bank and selected VMCS, never a
// second register image. Physical CPU pinning/exclusion is provided by caller.
class cpu_registers final {
public:
    cpu_registers(uint64_t* gpr,const cpu_vmcs_io& io) noexcept : _gpr(gpr),_io(io) {}
    bool read(unsigned,uint64_t&) const noexcept;
    bool write(unsigned,uint64_t) noexcept;
private:
    uint64_t* _gpr;
    cpu_vmcs_io _io;
};

}
