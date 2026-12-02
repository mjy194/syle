#include "hvcpu.hpp"
#include "abi.h"

namespace {

bool valid(const lvs_ops* ops) noexcept {
    return ops && ops->save_fx && ops->load_fx && ops->read_msr &&
           ops->write_msr && ops->enter;
}

bool same(const lvs_ops& a, const lvs_ops& b) noexcept {
    return a.ctx == b.ctx && a.save_fx == b.save_fx && a.load_fx == b.load_fx &&
           a.read_msr == b.read_msr && a.write_msr == b.write_msr &&
           a.enter == b.enter;
}

bool capture(lvs_image& image, const lvs_ops& ops) noexcept {
    if (!ops.save_fx(ops.ctx, image.fx)) return false;
    for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
        if (!ops.read_msr(ops.ctx, lvs_msr_ids[i], &image.msr[i])) return false;
    return true;
}

} // namespace

namespace syle {

// Normal control flow explicitly reports restoration failure to the existing
// fail-stop/retry caller. The destructor covers any future early-return path:
// it must not let ordinary host execution escape with an un-restored image.
class hvcpu::host_scope final {
public:
    host_scope(hvcpu& cpu, const lvs_ops& ops) noexcept : _cpu(cpu), _ops(ops) {
        _cpu._data->owner = _ops;
        _cpu._data->host_dirty = true;
    }
    ~host_scope() noexcept {
        if (_active && !_cpu.restore_host(&_ops)) __builtin_trap();
    }
    host_scope(const host_scope&) = delete;
    host_scope& operator=(const host_scope&) = delete;
    host_scope(host_scope&&) = delete;
    host_scope& operator=(host_scope&&) = delete;

    [[nodiscard]] lvs_result finish(lvs_result result) noexcept {
        _active = false;
        return _cpu.restore_host(&_ops) ? result : LVS_HOST_DIRTY;
    }

private:
    hvcpu& _cpu;
    const lvs_ops _ops;
    bool _active{true};
};

bool hvcpu::aligned() const noexcept {
    return _data && reinterpret_cast<uintptr_t>(_data) % alignof(lvs_state) == 0;
}

bool hvcpu::init() noexcept {
    if (!aligned() || _data->ready || _data->host_dirty) return false;
    for (unsigned i = 0; i < sizeof _data->guest.fx; ++i) _data->guest.fx[i] = 0;
    for (unsigned i = 0; i < LVS_MSR_COUNT; ++i) _data->guest.msr[i] = 0;
    _data->guest.fx[0] = 0x7f;
    _data->guest.fx[1] = 3;
    _data->guest.fx[24] = 0x80;
    _data->guest.fx[25] = 0x1f;
    _data->ready = true;
    _data->guest_valid = true;
    return true;
}

bool hvcpu::restore_host(const lvs_ops* ops) noexcept {
    if (!aligned() || !valid(ops) || !_data->ready) return false;
    if (!_data->host_dirty) return true;
    if (!same(_data->owner, *ops)) return false;
    bool ok = true;
    for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
        if (!ops->write_msr(ops->ctx, lvs_msr_ids[i], _data->host.msr[i])) ok = false;
    if (!ops->load_fx(ops->ctx, _data->host.fx)) ok = false;
    if (ok) _data->host_dirty = false;
    return ok;
}

lvs_result hvcpu::enter(const lvs_ops& ops) noexcept {
    if (!ops.load_fx(ops.ctx, _data->guest.fx)) return LVS_ENTRY_FAILED;
    for (unsigned i = 0; i < LVS_MSR_COUNT; ++i)
        if (!ops.write_msr(ops.ctx, lvs_msr_ids[i], _data->guest.msr[i]))
            return LVS_ENTRY_FAILED;
    if (!ops.enter(ops.ctx)) return LVS_ENTRY_FAILED;
    _data->guest_valid = false;
    if (!capture(_data->guest, ops)) return LVS_GUEST_CAPTURE_FAILED;
    _data->guest_valid = true;
    return LVS_EXIT;
}

lvs_result hvcpu::run(const lvs_ops* ops) noexcept {
    if (!aligned() || !valid(ops) || !_data->ready ||
        !_data->guest_valid || _data->host_dirty) return LVS_BAD_STATE;
    // Backend callbacks/context are copied before any callback can mutate the
    // supplied ops object. The retained bank owns the same snapshot on retry.
    const lvs_ops req = *ops;
    if (!capture(_data->host, req)) return LVS_CAPTURE_FAILED;
    host_scope restore(*this, req);
    return restore.finish(enter(req));
}

} // namespace syle

extern "C" bool syle_hvcpu_init(lvs_state* data) {
    syle::hvcpu cpu(data);
    return cpu.init();
}

extern "C" lvs_result syle_hvcpu_run(lvs_state* data, const lvs_ops* ops) {
    syle::hvcpu cpu(data);
    return cpu.run(ops);
}

extern "C" bool syle_hvcpu_restore_host(lvs_state* data, const lvs_ops* ops) {
    syle::hvcpu cpu(data);
    return cpu.restore_host(ops);
}
