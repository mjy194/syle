#include "vmem.hpp"
#include <new>
extern "C" {
#include "../firmware_memory.h"
#include "../core/instance.h"
}

namespace {
class operation_guard final {
public:
    explicit operation_guard(bool& busy) noexcept : _busy(busy), _entered(!busy) {
        if (_entered) _busy = true;
    }
    ~operation_guard() noexcept { if (_entered) _busy = false; }
    operation_guard(const operation_guard&) = delete;
    operation_guard& operator=(const operation_guard&) = delete;
    explicit operator bool() const noexcept { return _entered; }
private:
    bool& _busy;
    bool _entered;
};

bool record_empty(const firmware_memory& memory) noexcept {
    if (memory.paging_policy || memory.startup_paging_policy || memory.prepared ||
        memory.quarantined || memory.eptp || memory.rejected_token ||
        memory.mmio_pd_page || memory.mmio_pt_count || memory.flash_pages || memory.physical_bits ||
        memory.owner.context || memory.owner.allocate || memory.owner.release ||
        memory.owner.map || memory.owner.writeback) return false;
    for (unsigned i = 0; i < FWM_RAM_PAGES; ++i) if (memory.ram[i]) return false;
    for (unsigned i = 0; i < FWM_FLASH_PAGES; ++i) if (memory.flash[i]) return false;
    for (unsigned i = 0; i < FWM_TABLE_PAGES; ++i) if (memory.tables[i]) return false;
    for (unsigned i = 0; i < FWM_HASH_SLOTS; ++i) if (memory.owned_hash[i]) return false;
    for (unsigned i = 0; i < FWM_MMIO_HIGH_PDS; ++i) if (memory.mmio_high_pd_pages[i]) return false;
    for (unsigned i = 0; i < FWM_MAX_MMIO_BARS; ++i)
        if (memory.mmio_pt_pages[i] || memory.mmio_bars[i].size) return false;
    return true;
}
}

namespace syle {
mem_coord::mem_coord(const fwm_cpp_lifecycle_ops& ops) noexcept : _ops(ops) {}
mem_coord::~mem_coord() noexcept { if (_published) __builtin_trap(); }
bool mem_coord::bind_provider(const void* provider) noexcept {
    if (!provider || (_provider && _provider != provider)) return false;
    _provider = provider;
    return true;
}
bool mem_coord::matches(const fwm_cpp_lifecycle_ops& ops) const noexcept {
    return _ops.context == ops.context && _ops.can_release == ops.can_release &&
           _ops.can_retain == ops.can_retain;
}
bool mem_coord::can_release(const firmware_memory& record) const noexcept {
    return _provider && (!_published || _ops.can_release(_ops.context, &record));
}
bool mem_coord::can_retain(const firmware_memory& record) const noexcept {
    return _provider && _ops.can_retain(_ops.context, &record);
}
void mem_coord::publish() noexcept { _published = true; }
void mem_coord::released() noexcept { _published = false; }

hvmem::hvmem(firmware_memory& record, mem_coord& coord) noexcept
    : _record(record), _coord(coord) {}
hvmem::~hvmem() noexcept { if (!closed()) __builtin_trap(); }
bool hvmem::closed() const noexcept {
    return !_busy && (_phase == fwm_cpp_empty || _phase == fwm_cpp_closed) && record_empty(_record);
}
bool hvmem::owns(const firmware_memory* record) const noexcept { return &_record == record; }
bool hvmem::can_reset(bool retained) const noexcept {
    return !_busy && (retained ? _phase == fwm_cpp_retained : closed());
}
bool hvmem::open(const sg_memory_ops& ops, const void* code, size_t code_size,
                 const void* vars, size_t vars_size, unsigned bits) noexcept {
    if (!closed() || !_coord.provider() || _generation == UINT64_MAX) return false;
    operation_guard operation(_busy);
    if (!operation) return false;
    _phase = fwm_cpp_opening;
    ++_generation;
    if (!fwm_prepare(&_record, &ops, code, code_size, vars, vars_size, bits)) {
        // fwm_prepare may have freed only a prefix during its own unwind.
        // Keep the exact original bank and allocator callbacks until close.
        _phase = _record.quarantined ? fwm_cpp_quarantined : fwm_cpp_failed;
        return false;
    }
    _phase = fwm_cpp_ready;
    return true;
}
bool hvmem::publish() noexcept {
    operation_guard operation(_busy);
    if (!operation) return false;
    if (_phase != fwm_cpp_ready && _phase != fwm_cpp_published) return false;
    if (!_record.prepared || _record.quarantined) return false;
    _coord.publish();
    _phase = fwm_cpp_published;
    return true;
}
bool hvmem::try_close() noexcept {
    if (_busy) return false;
    if (closed()) return true;
    operation_guard operation(_busy);
    if (!operation) return false;
    if (_phase == fwm_cpp_opening || _phase == fwm_cpp_quarantined) return false;
    if (!_coord.can_release(_record)) return false;
    _phase = fwm_cpp_closing;
    if (!fwm_release(&_record)) {
        _phase = _record.quarantined ? fwm_cpp_quarantined : fwm_cpp_failed;
        return false;
    }
    _coord.released();
    _phase = fwm_cpp_closed;
    return true;
}
bool hvmem::retain() noexcept {
    operation_guard operation(_busy);
    if (!operation) return false;
    if (_phase != fwm_cpp_published && _phase != fwm_cpp_retained) return false;
    if (!_record.prepared || _record.quarantined || !_coord.can_retain(_record)) return false;
    _phase = fwm_cpp_retained;
    return true;
}
bool hvmem::warm_reset(const uint8_t* code, size_t bytes) noexcept {
    operation_guard operation(_busy);
    if (!operation) return false;
#ifdef SYLE_M2_WINDOWS
    if (_phase != fwm_cpp_retained || _generation == UINT64_MAX ||
        !_coord.can_retain(_record)) return false;
    ++_generation;
    _phase = fwm_cpp_opening;
    if (!fwm_warm_reset(&_record, code, bytes)) {
        _phase = _record.quarantined ? fwm_cpp_quarantined : fwm_cpp_failed;
        return false;
    }
    // DMA mappings may intentionally remain owned across this path. Retain
    // the publication obligation even while no guest VMCS is attached.
    _phase = fwm_cpp_ready;
    return true;
#else
    (void)code;
    (void)bytes;
    return false;
#endif
}
fwm_cpp_info hvmem::query() const noexcept {
    return {_phase, _generation, _coord.published(), _coord.provider(), _coord.machine()};
}

vmem::vmem(hvmem& memory, const void* machine) noexcept : _memory(memory), _machine(machine) {}
vmem::~vmem() noexcept { if (!_memory.closed()) __builtin_trap(); }
bool vmem::prepare(const sg_memory_ops& ops, const void* code, size_t code_size,
                   const void* vars, size_t vars_size, unsigned bits) noexcept {
    return _machine && _memory.open(ops, code, code_size, vars, vars_size, bits);
}
bool vmem::prepare_reuse(bool retained) const noexcept {
    return _machine && _memory.can_reset(retained);
}
bool vmem::warm_reset(const uint8_t* code, size_t bytes) noexcept {
    return _machine && _memory.warm_reset(code, bytes);
}
bool vmem::retain() noexcept { return _machine && _memory.retain(); }
bool vmem::try_close() noexcept { return _memory.try_close(); }
bool vmem::closed() const noexcept { return _memory.closed(); }
}

namespace {
struct memory_binding final {
    syle::mem_coord _coord;
    syle::hvmem _physical;
    syle::vmem _logical;
    memory_binding(firmware_memory& memory, const fwm_cpp_lifecycle_ops& ops) noexcept
        : _coord(ops), _physical(memory, _coord), _logical(_physical, ops.context) {}
};
// Raw storage only: no dynamic initializer, global destructor, heap or copied
// firmware bank. hv registers and drains this stable service before shutdown.
alignas(memory_binding) constinit unsigned char binding_storage[sizeof(memory_binding)]{};
constinit memory_binding* active_binding{};

int drain_memory(void* context) {
    const auto* binding = static_cast<const memory_binding*>(context);
    return binding && binding == active_binding && binding->_logical.closed() ? 0 : 1;
}
constinit const hv_instance_service memory_service{drain_memory};
memory_binding* find_binding(const firmware_memory* memory) noexcept {
    return active_binding && active_binding->_physical.owns(memory) ? active_binding : nullptr;
}
}

extern "C" bool fwm_cpp_bind(firmware_memory* memory, const fwm_cpp_lifecycle_ops* ops) {
    if (!memory || !ops || !ops->context || !ops->can_release || !ops->can_retain) return false;
    if (!active_binding) {
        if (!record_empty(*memory)) return false;
        active_binding = ::new (static_cast<void*>(binding_storage)) memory_binding(*memory, *ops);
    }
    if (!active_binding->_physical.owns(memory) || !active_binding->_coord.matches(*ops)) return false;
    const void* provider = nullptr;
    return hv_management_register_service(&memory_service, active_binding, &provider) &&
           active_binding->_coord.bind_provider(provider);
}
extern "C" bool fwm_cpp_can_reset(const firmware_memory* memory, bool retained) {
    auto* binding = find_binding(memory);
    return binding && binding->_logical.prepare_reuse(retained);
}
extern "C" bool fwm_cpp_prepare(firmware_memory* memory, const sg_memory_ops* ops,
                                const void* code, size_t code_size,
                                const void* vars, size_t vars_size, unsigned bits) {
    auto* binding = find_binding(memory);
    return binding && ops && binding->_logical.prepare(*ops, code, code_size, vars, vars_size, bits);
}
extern "C" bool fwm_cpp_publish(firmware_memory* memory) {
    auto* binding = find_binding(memory);
    return binding && binding->_physical.publish();
}
extern "C" bool fwm_cpp_release(firmware_memory* memory) {
    auto* binding = find_binding(memory);
    return binding && binding->_logical.try_close();
}
extern "C" bool fwm_cpp_retain(firmware_memory* memory) {
    auto* binding = find_binding(memory);
    return binding && binding->_logical.retain();
}
extern "C" bool fwm_cpp_warm_reset(firmware_memory* memory, const uint8_t* code, size_t bytes) {
    auto* binding = find_binding(memory);
    return binding && binding->_logical.warm_reset(code, bytes);
}
extern "C" bool fwm_cpp_query(const firmware_memory* memory, fwm_cpp_info* out) {
    auto* binding = find_binding(memory);
    if (!binding || !out) return false;
    *out = binding->_physical.query();
    return true;
}
