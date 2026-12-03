#include "compat/legacy_bridge.hpp"
#include "vmm.hpp"
#include "support/busy_scope.hpp"
extern "C" {
#include "../hv/firmware_memory.h"
}

namespace {
using syle::memory_binding;
bool stopped(void* context) {
    auto& b=*static_cast<memory_binding*>(context);
    return b._ops.quiescent(b._ops.context,&b._record);
}
bool invalidate(void* context,uint64_t root) {
    auto& b=*static_cast<memory_binding*>(context);
    return b._ops.invalidate(b._ops.context,&b._record,root);
}
bool detached(void* context) {
    auto& b=*static_cast<memory_binding*>(context);
    return b._coord.can_release(b._record);
}
bool release_pages(void* context) {
    return static_cast<memory_binding*>(context)->_physical.try_close();
}
bool resolve(void* context,uint64_t offset,uint64_t* hpa) {
    const auto& p=*static_cast<memory_binding::pages*>(context);
    if((offset&4095)||offset>=p.size)return false;
    *hpa=p.tokens[offset/4096];return *hpa!=0;
}
unsigned cache_type(void* context,uint64_t offset) {
    const auto& p=*static_cast<memory_binding::pages*>(context);
    return fwm_leaf_type(p.record,p.gpa+offset)>>3;
}
bool map_bar(void* context,unsigned slot,uint64_t gpa,uint64_t hpa,size_t size,
             const fwm_mmio_hole* holes,bool large,bool wc) {
    return static_cast<memory_binding*>(context)->map_bar(slot,gpa,hpa,size,holes,large,wc);
}
bool unmap_bar(void* context,unsigned slot) {
    return static_cast<memory_binding*>(context)->unmap_bar(slot);
}
bool update_types(void* context) {
    return static_cast<memory_binding*>(context)->_logical.refresh_types();
}
}
namespace syle {
bool memory_binding::prepare(const sg_memory_ops& ops,const void* code,size_t code_size,
                             const void* vars,size_t vars_size,unsigned bits) noexcept {
    if(!can_reset(false))return false;
    detail::busy_scope guard(_busy);
    if(!_physical.open(ops,code,code_size,vars,vars_size,bits))return false;
    _setup_failed=true;
    if(!_tables.initialize({bits,true,true,true,true},fwm_table_pages(&_record),
                           {this,stopped,invalidate,detached,release_pages}))return false;
    auto add=[&](unsigned slot,uint64_t gpa,uint64_t size,const uint64_t* tokens,region_kind kind,unsigned permissions) {
        if(!size)return true;
        _backends[slot]={&_record,tokens,gpa,size};
        return _logical.add({gpa,size,kind,permissions,6,
            {backing_kind::pages,0,&_backends[slot],resolve,cache_type}});
    };
    if(!add(0,0,FWM_RAM_SIZE,_record.ram,region_kind::ram,7)||
       !add(1,FWL_TOP,FWM_HIGH_BYTES,_record.ram+FWM_RAM_SIZE/4096,region_kind::ram,7)||
       !add(2,_record.layout.vars.base,_record.layout.vars.size,_record.flash,region_kind::rom,1)||
       !add(3,_record.layout.code.base,_record.layout.code.size,
            _record.flash+_record.layout.vars.size/4096,region_kind::rom,5))return false;
    _record.eptp=_tables.eptp();
    _record.address_space={this,::map_bar,::unmap_bar,update_types};
    _setup_failed=false;return true;
}
bool memory_binding::publish() noexcept {
    if(_busy||_setup_failed||_logical.failed())return false;
    detail::busy_scope guard(_busy);
    return _physical.publish()&&_logical.publish();
}
bool memory_binding::synchronize() noexcept {
    if(_busy||_setup_failed||_logical.failed())return false;
    detail::busy_scope guard(_busy);
    return _logical.synchronize();
}
bool memory_binding::close() noexcept {
    if(_busy)return false;
    detail::busy_scope guard(_busy);
    // Failed allocation may precede EPT initialization. Never lose that owner.
    if(!_logical.close_regions()||!_physical.try_close())return false;
    for(auto& n:_bar_counts)n=0;
    _setup_failed=false;return true;
}
bool memory_binding::retain() noexcept {
    if(_busy||_setup_failed||_logical.failed())return false;
    detail::busy_scope guard(_busy);
    if(!_physical.retain())return false;
    _logical.suspend();return true;
}
bool memory_binding::warm_reset(const uint8_t* code,size_t bytes) noexcept {
    if(_busy||_setup_failed||_logical.failed())return false;
    detail::busy_scope guard(_busy);
    _logical.suspend();
    return _physical.warm_reset(code,bytes);
}
bool memory_binding::unmap_bar(unsigned slot) noexcept {
    static_assert(FWM_MAX_MMIO_BARS==96);
    if(slot>=96||_setup_failed||!_tables.can_edit())return false;
    while(_bar_counts[slot]) {
        const unsigned i=_bar_counts[slot]-1;
        if(!_logical.remove(_bar_bases[slot][i]))return false;
        --_bar_counts[slot];
    }
    _record.mmio_bars[slot]={};return true;
}
bool memory_binding::map_bar(unsigned slot,uint64_t gpa,uint64_t hpa,size_t size,
                             const fwm_mmio_hole* holes,bool large,bool wc) noexcept {
    if(slot>=96||_setup_failed||!_tables.can_edit())return false;
    // Platform validation ran before this hook. Check inventory overlap before
    // withdrawing the old BAR, including trapped pages with no EPT leaf.
    const auto old=_record.mmio_bars[slot];
    for(uint64_t offset=0;offset<size;offset+=4096) {
        const auto* r=_logical.find(gpa+offset);
        if(r&&(!old.size||r->gpa<old.gpa||r->gpa+ r->size>old.gpa+old.size))return false;
    }
    if(!unmap_bar(slot))return false;
    auto trapped=[&](uint64_t off) {
        for(unsigned j=0;holes&&j<2;++j)
            if(holes[j].size&&off<holes[j].offset+holes[j].size&&holes[j].offset<off+4096)return true;
        return false;
    };
    for(uint64_t start=0;start<size;) {
        bool hole=trapped(start);
        uint64_t end=start+4096;
        while(end<size&&trapped(end)==hole)end+=4096;
        auto& count=_bar_counts[slot];
        if(count==5){_setup_failed=true;_logical.suspend();return false;}
        mem_region region{gpa+start,end-start,region_kind::mmio,3,wc?1u:0u,
            {hole?backing_kind::trapped:backing_kind::contiguous,hpa+start},large};
        // Retain every registered fragment on a partial mapping failure.
        _bar_bases[slot][count++]=region.gpa;
        if(!_logical.add(region)){_setup_failed=true;_logical.suspend();return false;}
        start=end;
    }
    _record.mmio_bars[slot]={gpa,hpa,size,large};return true;
}
}


/* Composition and legacy ABI selection live here, outside memory behavior. */
namespace {
int drain_memory(void* context) {
    const auto* binding = static_cast<const syle::memory_binding*>(context);
    return binding && binding->closed() ? 0 : 1;
}
constinit const hv_instance_service memory_service{drain_memory};
syle::memory_binding* find_binding(const firmware_memory* memory) noexcept {
    return syle::management().find_memory(memory);
}
}

namespace syle {
memory_binding* vmm::find_memory(const firmware_memory* memory) noexcept {
    auto* binding = _memory.get();
    return binding && binding->_physical.owns(memory) ? binding : nullptr;
}
bool vmm::bind_memory(firmware_memory* memory, const fwm_cpp_lifecycle_ops* ops) noexcept {
    if (!memory || !ops || !ops->context || !ops->can_release || !ops->can_retain || !ops->quiescent || !ops->invalidate ||
        _manager_closed || _transitioning ||
        (_phase != HV_INSTANCE_ENABLED && _phase != HV_INSTANCE_DISABLED)) return false;
    auto* binding = _memory.get();
    const bool fresh = !binding;
    if (fresh) {
        for (auto& cpu : _vm._cpus) if (cpu.get()) return false;
        if (!hvmem::accepts(*memory)) return false;
        binding = &_memory.construct(*memory, *ops);
    }
    if (!binding->_physical.owns(memory) || !binding->_coord.matches(*ops)) return false;
    const void* provider = nullptr;
    if (!register_service(&memory_service, binding, &provider)) {
        if (fresh) _memory.reset();
        return false;
    }
    if (!binding->_coord.bind_provider(provider)) __builtin_trap();
    _vm._memory = &binding->_logical;
    return true;
}
}
extern "C" bool fwm_cpp_bind(firmware_memory* memory, const fwm_cpp_lifecycle_ops* ops) {
    return syle::management().bind_memory(memory, ops);
}
extern "C" bool fwm_cpp_can_reset(const firmware_memory* memory, bool retained) {
    auto* binding = find_binding(memory);
    return binding && binding->can_reset(retained);
}
extern "C" bool fwm_cpp_prepare(firmware_memory* memory, const sg_memory_ops* ops,
                                const void* code, size_t code_size,
                                const void* vars, size_t vars_size, unsigned bits) {
    auto* binding = find_binding(memory);
    return binding && ops && binding->prepare(*ops, code, code_size, vars, vars_size, bits);
}
extern "C" bool fwm_cpp_publish(firmware_memory* memory) {
    auto* binding = find_binding(memory);
    return binding && binding->publish();
}
extern "C" bool fwm_cpp_release(firmware_memory* memory) {
    auto* binding = find_binding(memory);
    return binding && binding->close();
}
extern "C" bool fwm_cpp_retain(firmware_memory* memory) {
    auto* binding = find_binding(memory);
    return binding && binding->retain();
}
extern "C" bool fwm_cpp_warm_reset(firmware_memory* memory, const uint8_t* code, size_t bytes) {
    auto* binding = find_binding(memory);
    return binding && binding->warm_reset(code, bytes);
}
extern "C" bool fwm_cpp_query(const firmware_memory* memory, fwm_cpp_info* out) {
    auto* binding = find_binding(memory);
    if (!binding || !out) return false;
    *out = binding->_physical.query();
    // The old runner uses this state to choose retained restart vs full cleanup.
    // A healthy backing owner cannot hide a failed region/EPT transaction.
    if ((binding->_setup_failed || binding->_logical.failed()) &&
        (out->phase==fwm_cpp_ready || out->phase==fwm_cpp_published || out->phase==fwm_cpp_retained))
        out->phase=fwm_cpp_failed;
    return true;
}

extern "C" bool fwm_cpp_synchronize(firmware_memory* memory) {
    auto* binding=find_binding(memory);
    return binding&&binding->synchronize();
}
extern "C" bool fwm_cpp_can_enter(const firmware_memory* memory) {
    auto* binding=find_binding(memory);
    return binding&&binding->_logical.ready();
}
