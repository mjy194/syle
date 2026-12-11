#include "../hv/vmx/vmx_backend.hpp"
#include "../mach/firmware_mem_binding.hpp"
#include "../mach/mach_mem_api.h"
#include "../vmm.hpp"
namespace syle { vmm &management() noexcept; }
#include "../hv/abi/cpu_abi.h"

extern "C" {
    #include "../../hv/core/instance.h"
    #include "../../hv/firmware_memory.h"
}
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/mman.h>

namespace {
    alignas(syle::mach::firmware_mem_slot) unsigned char global_slot_storage[sizeof(syle::mach::firmware_mem_slot)]{};
    syle::mach::firmware_mem_slot *global_slot{};

    syle::mach::firmware_mem_slot &management_slot() noexcept {
        if (!global_slot)
            global_slot = ::new (static_cast<void *>(global_slot_storage)) syle::mach::firmware_mem_slot();
        return *global_slot;
    }
    syle::mach::firmware_mem_binding *find_mem(const firmware_memory *m) noexcept {
        return syle::mach::find_firmware_memory(syle::management(), m);
    }
    bool mem_bind(firmware_memory *m, const fwm_cpp_lifecycle_ops *ops) noexcept {
        return management_slot().bind(syle::management(), m, ops);
    }
    bool mem_can_reset(const firmware_memory *m, bool retained) noexcept {
        auto *b = find_mem(m);
        return b && b->can_reset(retained);
    }
    bool mem_prepare(firmware_memory *m, const sg_memory_ops *ops, const void *code, size_t code_size,
                     const void *vars, size_t vars_size, unsigned bits) noexcept {
        auto *b = find_mem(m);
        return b && ops && b->prepare(*ops, code, code_size, vars, vars_size, bits);
    }
    bool mem_publish(firmware_memory *m) noexcept {
        auto *b = find_mem(m);
        return b && b->publish();
    }
    bool mem_release(firmware_memory *m) noexcept {
        auto *b = find_mem(m);
        return b && b->close();
    }
    bool mem_retain(firmware_memory *m) noexcept {
        auto *b = find_mem(m);
        return b && b->retain();
    }
    bool mem_warm_reset(firmware_memory *m, const uint8_t *code, size_t bytes) noexcept {
        auto *b = find_mem(m);
        return b && b->warm_reset(code, bytes);
    }
    bool mem_query(const firmware_memory *m, fwm_cpp_info *out) noexcept {
        auto *b = find_mem(m);
        if (!b || !out)
            return false;
        *out = b->query();
        return true;
    }
    bool mem_synchronize(firmware_memory *m) noexcept {
        auto *b = find_mem(m);
        return b && b->synchronize();
    }
    bool mem_can_enter(const firmware_memory *m) noexcept {
        auto *b = find_mem(m);
        return b && b->can_enter();
    }

    constexpr unsigned page_count = FWM_RAM_PAGES + FWM_FLASH_PAGES + FWM_TABLE_PAGES + 1;
    constexpr uint64_t base = UINT64_C(0x100000000);

    struct allocator {
            unsigned char *_bytes{};
            bool _used[page_count]{};
            unsigned _allocations{}, _releases{}, _live{}, _maps{}, _reclaimed_ram{};
            unsigned _fail_allocate{}, _fail_release{}, _duplicate_at{}, _fail_map{};
    };

    struct guards {
            const firmware_memory *_memory{};
            bool _release{}, _retain{};
            bool _quiescent{true}, _invalidate{true};
            unsigned _invalidations{};
            unsigned _release_calls{}, _retain_calls{};
            bool _reenter{};
            unsigned _reentry_checks{};
    };

    allocator pages;
    firmware_memory memory;
    firmware_memory foreign_memory;
    lvs_state cpu_bank;
    unsigned entries{};

    bool save_fx(void *, uint8_t *out) {
        std::memset(out, 0, 512);
        return true;
    }

    bool load_fx(void *, const uint8_t *) {
        return true;
    }

    bool read_msr(void *, uint32_t, uint64_t *out) {
        *out = 0;
        return true;
    }

    bool write_msr(void *, uint32_t, uint64_t) {
        return true;
    }

    bool enter(void *) {
        ++entries;
        return true;
    }

    const lvs_ops cpu_ops{nullptr, save_fx, load_fx, read_msr, write_msr, enter};
    guards checks{&memory};

    int memory_drained() {
        auto *binding = syle::mach::find_firmware_memory(syle::management(), &memory);
        return binding && binding->closed() ? 0 : 1;
    }

    int prepare_empty(void *, uint64_t) {
        return 0;
    }

    int empty(void *) {
        return 0;
    }

    const guest_backend backend{prepare_empty, empty, empty, empty, nullptr, nullptr, nullptr};
    const sg_memory_ops *reentry_allocation{};
    const unsigned char *reentry_code{};
    const unsigned char *reentry_vars{};

    void attempt_reentry(guards &guard) {
        if (!guard._reenter)
            return;
        ++guard._reentry_checks;
        fwm_cpp_info before{}, after{};
        assert(mem_query(guard._memory, &before));
        assert(!mem_release(&memory));
        assert(!mem_retain(&memory));
        assert(!mem_publish(&memory));
        assert(!mem_can_reset(&memory, false) && !mem_can_reset(&memory, true));
        assert(!mem_warm_reset(&memory, reentry_code, 4096));
        assert(!mem_prepare(&memory, reentry_allocation, reentry_code, 4096, reentry_vars, 4096, 36));
        assert(memory_drained() != 0);
        assert(mem_query(guard._memory, &after));
        assert(before.phase == after.phase && before.generation == after.generation &&
               before.published == after.published);
    }

    unsigned index(uint64_t physical) {
        assert(physical >= base && (physical - base) / 4096 < page_count && !(physical & 4095));
        return static_cast<unsigned>((physical - base) / 4096);
    }

    void reclaim_cold_ram(allocator &pool, unsigned upto) {
        if (upto > FWM_RAM_PAGES)
            upto = FWM_RAM_PAGES;
        if (upto > pool._reclaimed_ram) {
            for (unsigned i = pool._reclaimed_ram; i < upto; ++i) {
                const auto *q = reinterpret_cast<const uint64_t *>(pool._bytes + static_cast<size_t>(i) * 4096);
                for (size_t j = 0; j < 4096 / sizeof(uint64_t); ++j)
                    assert(q[j] == 0);
            }
            (void)madvise(pool._bytes + static_cast<size_t>(pool._reclaimed_ram) * 4096,
                          static_cast<size_t>(upto - pool._reclaimed_ram) * 4096, MADV_DONTNEED);
            pool._reclaimed_ram = upto;
        }
    }

    uint64_t allocate(void *context) {
        auto &pool = *static_cast<allocator *>(context);
        const unsigned request = ++pool._allocations;
        if (request == pool._fail_allocate)
            return 0;
        if (request == pool._duplicate_at)
            return base;
        if (request > 4096 && request <= FWM_RAM_PAGES && ((request - 1) & 4095u) == 0)
            reclaim_cold_ram(pool, request - 1);
        else if (request == FWM_RAM_PAGES + 1)
            reclaim_cold_ram(pool, FWM_RAM_PAGES);
        assert(request <= page_count && !pool._used[request - 1]);
        if (request <= FWM_RAM_PAGES)
            std::memset(pool._bytes + static_cast<size_t>(request - 1) * 4096, 0xa5, 4096);
        pool._used[request - 1] = true;
        ++pool._live;
        return base + static_cast<uint64_t>(request - 1) * 4096;
    }

    bool release(void *context, uint64_t physical) {
        auto &pool = *static_cast<allocator *>(context);
        const unsigned slot = index(physical);
        assert(pool._used[slot]);
        ++pool._releases;
        if (slot + 1 == pool._fail_release)
            return false;
        pool._used[slot] = false;
        --pool._live;
        return true;
    }

    void reclaim_if_zeroed(allocator &pool, unsigned from, unsigned to) {
        if (from >= to || to > FWM_RAM_PAGES)
            return;
        for (unsigned i = from; i < to; ++i) {
            const auto *q = reinterpret_cast<const uint64_t *>(pool._bytes + static_cast<size_t>(i) * 4096);
            for (size_t j = 0; j < 4096 / sizeof(uint64_t); ++j)
                if (q[j] != 0)
                    return;
        }
        (void)madvise(pool._bytes + static_cast<size_t>(from) * 4096,
                      static_cast<size_t>(to - from) * 4096, MADV_DONTNEED);
    }

    void *map(void *context, uint64_t physical) {
        auto &pool = *static_cast<allocator *>(context);
        const unsigned slot = index(physical);
        assert(pool._used[slot]);
        if (++pool._maps == pool._fail_map)
            return nullptr;
        /* Opportunistically reclaim zeroed warm_reset RAM chunks in 16 MiB batches
         * (after cold prepare has already hard-asserted zeroing), keeping slots 0..1 resident. */
        if (pool._reclaimed_ram == FWM_RAM_PAGES && slot >= 4096 && slot < FWM_RAM_PAGES && (slot & 4095u) == 0) {
            const unsigned from = (slot == 4096u) ? 2u : (slot - 4096u);
            reclaim_if_zeroed(pool, from, slot);
        } else if (pool._reclaimed_ram == FWM_RAM_PAGES && slot == FWM_RAM_PAGES) {
            const unsigned from = (FWM_RAM_PAGES > 4096u) ? ((FWM_RAM_PAGES - 1u) & ~4095u) : 2u;
            reclaim_if_zeroed(pool, from < 2u ? 2u : from, FWM_RAM_PAGES);
        }
        return pool._bytes + static_cast<size_t>(slot) * 4096;
    }

    bool writeback(void *context, uint64_t physical) {
        auto &pool = *static_cast<allocator *>(context);
        return pool._used[index(physical)];
    }

    bool can_release(void *context, const firmware_memory *original) {
        auto &guard = *static_cast<guards *>(context);
        assert(original == guard._memory);
        ++guard._release_calls;
        attempt_reentry(guard);
        return guard._release;
    }

    bool can_retain(void *context, const firmware_memory *original) {
        auto &guard = *static_cast<guards *>(context);
        assert(original == guard._memory);
        ++guard._retain_calls;
        attempt_reentry(guard);
        return guard._retain;
    }

    bool quiescent(void *context, const firmware_memory *record) {
        auto &guard = *static_cast<guards *>(context);
        assert(record == guard._memory);
        return guard._quiescent;
    }

    bool invalidate(void *context, const firmware_memory *record, uint64_t root) {
        auto &guard = *static_cast<guards *>(context);
        assert(record == guard._memory && root == record->eptp);
        ++guard._invalidations;
        return guard._invalidate;
    }

    void reset_allocator() {
        assert(!pages._live);
        auto *bytes = pages._bytes;
        (void)madvise(bytes, static_cast<size_t>(page_count) * 4096, MADV_DONTNEED);
        pages = allocator{};
        pages._bytes = bytes;
    }

    fwm_cpp_info info() {
        fwm_cpp_info result{};
        assert(mem_query(&memory, &result));
        return result;
    }

    struct vmx_stage2_test_backend : syle::vmx::backend {
            static syle::hv_status probe(syle::hv_caps &caps) noexcept {
                caps = {};
                caps.vendor = syle::hv_vendor::intel_vmx;
                caps.phys_addr_bits = 48u;
                return syle::hv_status::ok;
            }
    };

    void init_test_hv_backend(syle::vmm &root) {
        syle::host_ops ops{};
        assert(root.init_hv_backend<vmx_stage2_test_backend>(ops) == syle::hv_status::ok);
        assert(root.arch().is_ready());
    }
}  // namespace

namespace {
    struct mock_cpu_state {
        uint32_t id{};
        int32_t pcpu{-1};
        uint64_t token{};
    };
    struct mock_vcpu_backend {
        static constexpr syle::hv_vendor vendor = syle::hv_vendor::intel_vmx;
        using cpu_state = mock_cpu_state;
        inline static bool fail_unbind = false;
        inline static uint32_t inits = 0;
        inline static uint32_t destroys = 0;
        static syle::hv_status probe(syle::hv_caps &c) noexcept { c.vendor = vendor; return syle::hv_status::ok; }
        static syle::hv_status enable_pcpu(uint32_t) noexcept { return syle::hv_status::ok; }
        static syle::hv_status disable_pcpu(uint32_t) noexcept { return syle::hv_status::ok; }
        static syle::hv_status mmu_init(const syle::host_ops &, const syle::hv_caps &, uint16_t, uint64_t &pa, uint64_t &tok) noexcept {
        pa = 0x40000u; tok = pa | 0x1eu; return syle::hv_status::ok;
        }
        static syle::hv_status mmu_destroy(uint64_t) noexcept { return syle::hv_status::ok; }
        static syle::hv_status mmu_map(uint64_t, uint64_t, uint64_t, uint64_t, syle::mem_perm) noexcept { return syle::hv_status::ok; }
        static syle::hv_status mmu_unmap(uint64_t, uint64_t, uint64_t) noexcept { return syle::hv_status::ok; }
        static syle::hv_status mmu_protect(uint64_t, uint64_t, uint64_t, syle::mem_perm) noexcept { return syle::hv_status::ok; }
        static syle::hv_status mmu_flush(uint16_t, uint64_t) noexcept { return syle::hv_status::ok; }
        static syle::hv_status cpu_init(cpu_state &s, uint32_t id, uint64_t tok) noexcept {
        ++inits; s = {id, -1, tok}; return syle::hv_status::ok;
        }
        static syle::hv_status cpu_destroy(cpu_state &s) noexcept {
        ++destroys; s = {}; return syle::hv_status::ok;
        }
        static syle::hv_status cpu_bind(cpu_state &s, uint32_t p) noexcept { s.pcpu = static_cast<int32_t>(p); return syle::hv_status::ok; }
        static syle::hv_status cpu_unbind(cpu_state &s) noexcept {
        if (fail_unbind) { fail_unbind = false; return syle::hv_status::hw_fault; }
        s.pcpu = -1; return syle::hv_status::ok;
        }
        static syle::hv_status cpu_get_regs(cpu_state &, syle::hv_gprs &) noexcept { return syle::hv_status::ok; }
        static syle::hv_status cpu_set_regs(cpu_state &, const syle::hv_gprs &) noexcept { return syle::hv_status::ok; }
        static syle::hv_status cpu_get_sregs(cpu_state &, syle::hv_sregs &) noexcept { return syle::hv_status::ok; }
        static syle::hv_status cpu_set_sregs(cpu_state &, const syle::hv_sregs &) noexcept { return syle::hv_status::ok; }
        static syle::hv_status cpu_get_msr(cpu_state &, uint32_t, uint64_t &) noexcept { return syle::hv_status::ok; }
        static syle::hv_status cpu_set_msr(cpu_state &, uint32_t, uint64_t) noexcept { return syle::hv_status::ok; }
        static syle::hv_status cpu_set_controls(cpu_state &, const syle::hv_cpu_controls &) noexcept { return syle::hv_status::ok; }
        static syle::hv_status cpu_inject_event(cpu_state &, const syle::hv_event &) noexcept { return syle::hv_status::ok; }
        static syle::hv_status cpu_request_irq_window(cpu_state &, bool) noexcept { return syle::hv_status::ok; }
        static syle::hv_status cpu_run(cpu_state &, syle::hv_exit &) noexcept { return syle::hv_status::ok; }
    };
}  // namespace

int main() {
    void *allocation_bytes =
        mmap(nullptr, static_cast<size_t>(page_count) * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(allocation_bytes != MAP_FAILED);
    pages._bytes = static_cast<unsigned char *>(allocation_bytes);
    const sg_memory_ops allocation{&pages, allocate, release, map, writeback};
    const fwm_cpp_lifecycle_ops lifecycle{&checks, can_release, can_retain, quiescent, invalidate};
    unsigned char code[4096]{}, vars[4096]{};
    code[0] = 0x5a;
    reentry_allocation = &allocation;
    reentry_code = code;
    reentry_vars = vars;

    // Independent VMMs own independent bindings. VM calls its bound memory
    // directly; a failed close must retain only that root's resources.
    {
        syle::mach::firmware_mem_slot first_slot, second_slot;
        syle::vmm first(1), second(1);
        guards second_checks{&foreign_memory};
        const fwm_cpp_lifecycle_ops second_ops{&second_checks, can_release, can_retain, quiescent, invalidate};
        assert(first.initialize(1, &backend, &checks, nullptr, nullptr));
        assert(second.initialize(1, &backend, &second_checks, nullptr, nullptr));
        assert(!first_slot.bind(first, &memory, &lifecycle));  // Fail-closed until HV backend is initialized.
        init_test_hv_backend(first);
        init_test_hv_backend(second);
        assert(first_slot.bind(first, &memory, &lifecycle));
        assert(second_slot.bind(second, &foreign_memory, &second_ops));
        assert(first.arch().active_mems() == 1u && second.arch().active_mems() == 1u);
        auto *first_mem = first.memory();
        auto *second_mem = second.memory();
        assert(first_mem && second_mem && first_mem != second_mem);
        assert(syle::mach::find_firmware_memory(first, &memory)->_physical.query().hv_identity !=
               syle::mach::find_firmware_memory(second, &foreign_memory)->_physical.query().hv_identity);
        assert(!first_slot.bind(first, &foreign_memory, &second_ops));
        pages._fail_allocate = 2;
        pages._fail_release = 1;
        assert(!syle::mach::find_firmware_memory(first, &memory)->prepare(allocation, code, sizeof code, vars, sizeof vars, 36));
        assert(pages._live == 1);
        assert(first.shutdown() == -SYLE_GUEST_EQUARANTINED);
        assert(first.memory() == first_mem && pages._live == 1);
        assert(second.shutdown() == 0 && !second.memory());
        assert(!syle::mach::find_firmware_memory(second, &foreign_memory));
        pages._fail_release = 0;
        assert(syle::mach::find_firmware_memory(first, &memory)->close() && !pages._live);
        assert(first.shutdown() == 0 && !first.memory());
        assert(!first.arch().is_ready() && first.arch().active_mems() == 0u);
        assert(first.initialize(1, &backend, &second_checks, nullptr, nullptr));
        init_test_hv_backend(first);
        assert(first_slot.bind(first, &foreign_memory, &second_ops));
        assert(first.shutdown() == 0);
        reset_allocator();
    }

    // Real VMM SYLE_GUEST_CREATE -> backend.prepare() runs with vm._state.busy == true
    // and _state.state == SYLE_GUEST_READY. Both fresh bind_memory() and its failure
    // rollback unbind_memory() must succeed when runtime admission is closed and drained.
    {
        struct create_bind_ctx {
                syle::mach::firmware_mem_slot *slot{};
                syle::vmm *owner{};
                firmware_memory *mem{};
                const fwm_cpp_lifecycle_ops *ops{};
        };
        auto prepare_bind = [](void *raw, uint64_t) -> int {
            auto &c = *static_cast<create_bind_ctx *>(raw);
            return c.slot->bind(*c.owner, c.mem, c.ops) ? 0 : -1;
        };
        const guest_backend create_backend{prepare_bind, empty, empty, empty, nullptr, nullptr, nullptr};

        syle::mach::firmware_mem_slot created_slot;
        syle::vmm created(1);
        create_bind_ctx ctx{&created_slot, &created, &memory, &lifecycle};
        assert(created.initialize(1, &create_backend, &ctx, nullptr, nullptr));
        init_test_hv_backend(created);
        assert(created.enable() == 0);
        const int64_t handle = created.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
        assert(handle > 0);
        assert(created.memory() != nullptr);
        assert(created.call(1, SYLE_GUEST_DESTROY, static_cast<uint64_t>(handle), 0) == 0);
        assert(created.shutdown() == 0 && !created.memory());

        // Rollback path inside CREATE -> prepare when HV service slot is already occupied:
        // _vm.bind_memory() succeeds, register_service() fails, and _vm.unbind_memory() rolls back.
        syle::mach::firmware_mem_slot rollback_slot;
        syle::vmm rollback(1);
        create_bind_ctx rb_ctx{&rollback_slot, &rollback, &foreign_memory, &lifecycle};
        assert(rollback.initialize(1, &create_backend, &rb_ctx, nullptr, nullptr));
        init_test_hv_backend(rollback);
        const hv_instance_service dummy_svc{[](void *) -> int { return 0; }};
        const void *hv_id = nullptr;
        assert(rollback.register_service(&dummy_svc, nullptr, &hv_id));
        assert(rollback.enable() == 0);
        assert(rollback.call(1, SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == -SYLE_GUEST_EBACKEND);
        assert(!rollback.memory());
        assert(rollback.shutdown() == 0);
    }

    assert(!mem_bind(&memory, &lifecycle));
    assert(!mem_prepare(&memory, &allocation, code, sizeof code, vars, sizeof vars, 36));
    assert(!pages._allocations);
    assert(hv_management_register(&backend, &checks, nullptr, nullptr));
    init_test_hv_backend(syle::management());
    assert(mem_bind(&memory, &lifecycle));
    assert(mem_bind(&memory, &lifecycle));
    assert(info().hv_identity != nullptr && info().vm_identity == &checks);
    assert(!mem_bind(&foreign_memory, &lifecycle));
    assert(mem_can_reset(&memory, false) && !mem_can_reset(&memory, true));
    assert(memory_drained() == 0);

    // Real fwm_prepare unwinds unsuccessfully. Its exact HPA and callbacks must
    // survive; neither a new generation nor fresh-domain ZERO may overwrite it.
    pages._fail_allocate = 2;
    pages._fail_release = 1;
    assert(!mem_prepare(&memory, &allocation, code, sizeof code, vars, sizeof vars, 36));
    assert(info().phase == fwm_cpp_failed && info().generation == 1 && !info().published);
    assert(pages._live == 1 && memory.ram[0] == base && memory.owner.context == &pages);
    assert(!mem_can_reset(&memory, false));
    const unsigned allocations_before = pages._allocations;
    assert(!mem_prepare(&memory, &allocation, code, sizeof code, vars, sizeof vars, 36));
    assert(pages._allocations == allocations_before);
    assert(memory_drained() != 0);
    assert(!mem_release(&memory) && pages._live == 1);
    assert(!checks._release_calls);  // Never published: no hardware proof invented.
    pages._fail_release = 0;
    assert(mem_release(&memory) && !pages._live && !memory.owner.release);
    assert(info().phase == fwm_cpp_closed && mem_can_reset(&memory, false));

    auto &root = syle::management();
    auto *logical = root.memory();
    auto *binding = syle::mach::find_firmware_memory(root, &memory);
    assert(binding && root.stage2_memory() == &binding->_stage2);
    assert(root.enable() == 0 && lvs_init(&cpu_bank));
    // Before mem_prepare initializes Stage-2 EPT, bind_cpu must fail closed without leaking a vCPU slot.
    assert(!binding->_stage2.valid() && !root.bind_cpu(0, &cpu_bank));
    assert(root.cpu(0) == nullptr && !cpu_bank.execution && binding->_stage2.active_vcpus() == 0u);

    reset_allocator();
    assert(mem_prepare(&memory, &allocation, code, sizeof code, vars, sizeof vars, 36));
    const uint64_t first_page = memory.ram[0];
    assert(pages._live == FWM_RAM_PAGES + 2 + FWM_TABLE_PAGES);
    assert(info().phase == fwm_cpp_ready && info().generation == 2);
    checks._reenter = true;
    assert(logical->find(0)->kind == syle::region_kind::ram);
    assert(logical->find(memory.layout.code.base)->permissions == 5);
    assert(logical->find(memory.layout.vars.base)->permissions == 1);
    assert(root.bind_cpu(0, &cpu_bank));
    auto *bound_cpu = root.cpu(0);
    assert(bound_cpu && bound_cpu->has_hv_cpu() && bound_cpu->hv_cpu() != nullptr);
    assert(bound_cpu->hv_cpu()->backend_vendor() == syle::hv_vendor::intel_vmx &&
           bound_cpu->hv_cpu()->vcpu_id() == 0u);
    assert(binding->_stage2.active_vcpus() == 1u);
    assert(binding->_stage2.release_managed(root.arch()) == syle::hv_status::busy);
    assert(lvs_run(&cpu_bank, &cpu_ops) == LVS_BAD_STATE && !entries);
    assert(!mem_can_enter(&memory));
    assert(mem_publish(&memory) && info().published);
    assert(mem_can_enter(&memory) && lvs_run(&cpu_bank, &cpu_ops) == LVS_EXIT && entries == 1);
    const fwm_mmio_hole holes[2] = {{4096, 4096}, {12288, 4096}};
    checks._quiescent = false;
    assert(!fwm_map_mmio_bar_filtered(&memory, 0, 0x80000000, 0x200000000, 20480, holes));
    checks._quiescent = true;
    assert(fwm_map_mmio_bar_filtered(&memory, 0, 0x80000000, 0x200000000, 20480, holes));
    assert(logical->find(0x80001000)->backing.kind == syle::backing_kind::trapped);
    assert(logical->find(0x80002000)->backing.kind == syle::backing_kind::contiguous);
    syle::hv::mmu_map mapped{};
    assert(binding->translate(0x80001000, mapped) == syle::hv::mmu_rc::miss);
    assert(binding->translate(0x80002000, mapped) == syle::hv::mmu_rc::ok && mapped.hpa == 0x200002000);
    assert(!mem_can_enter(&memory) && lvs_run(&cpu_bank, &cpu_ops) == LVS_BAD_STATE && entries == 1);
    checks._invalidate = false;
    assert(!mem_synchronize(&memory) && !mem_can_enter(&memory));
    assert(lvs_run(&cpu_bank, &cpu_ops) == LVS_BAD_STATE && entries == 1);
    checks._invalidate = true;
    assert(mem_synchronize(&memory) && checks._invalidations >= 2);
    assert(lvs_run(&cpu_bank, &cpu_ops) == LVS_EXIT && entries == 2);
    assert(fwm_unmap_mmio_bar(&memory, 0) && !logical->find(0x80000000));
    assert(binding->translate(0x80002000, mapped) == syle::hv::mmu_rc::miss);
    assert(fwm_map_mmio_bar_large(&memory, 1, 0x80200000, 0x200200000, 0x200000, true));
    assert(binding->translate(0x80200000, mapped) == syle::hv::mmu_rc::ok && mapped.shift == 21 &&
           mapped.mtype == 1);
    assert(mem_synchronize(&memory) && fwm_unmap_mmio_bar(&memory, 1));
#ifdef SYLE_WINDOWS_GUEST
        assert(fwm_update_types(&memory) && !mem_can_enter(&memory));
        assert(mem_synchronize(&memory));
#endif

    assert(root.close_cpu(0, &cpu_bank));
    assert(root.cpu(0) == nullptr && !cpu_bank.execution && binding->_stage2.active_vcpus() == 0u);
    const unsigned full_count = pages._live;
    const unsigned released_before = pages._releases;
    assert(!mem_release(&memory) && !mem_retain(&memory));
    assert(pages._releases == released_before && pages._live == full_count && memory.prepared);
    assert(info().phase == fwm_cpp_published);
    assert(!mem_can_reset(&memory, false) && memory_drained() != 0);

    checks._retain = true;
    assert(mem_retain(&memory) && info().phase == fwm_cpp_retained);
    assert(mem_can_reset(&memory, true) && !mem_can_reset(&memory, false));
    assert(memory.ram[0] == first_page && pages._live == full_count);
#ifdef SYLE_WINDOWS_GUEST
        assert(fwm_warm_reset_supported());
        static_cast<unsigned char *>(map(&pages, first_page))[0] = 0xa5;
        checks._retain = false;
        assert(!mem_warm_reset(&memory, code, sizeof code));
        assert(info().phase == fwm_cpp_retained && info().generation == 2);
        checks._retain = true;
        assert(mem_warm_reset(&memory, code, sizeof code));
        assert(info().phase == fwm_cpp_ready && info().generation == 3 && info().published);
        assert(memory.ram[0] == first_page && pages._live == full_count);
        assert(!static_cast<unsigned char *>(map(&pages, first_page))[0]);
        assert(mem_publish(&memory));
        // A later failed warm reset may have cleared a prefix of RAM. It must
        // retain the same bank and reject both fresh ZERO and another warm retry.
        assert(mem_retain(&memory));
        static_cast<unsigned char *>(map(&pages, first_page))[0] = 0xa5;
        static_cast<unsigned char *>(map(&pages, memory.ram[1]))[0] = 0x5a;
        pages._fail_map = pages._maps + 2;
        assert(!mem_warm_reset(&memory, code, sizeof code));
        pages._fail_map = 0;
        assert(info().phase == fwm_cpp_failed && info().generation == 4 && info().published);
        assert(!mem_can_reset(&memory, false) && !mem_can_reset(&memory, true));
        assert(!mem_retain(&memory) && !mem_warm_reset(&memory, code, sizeof code));
        assert(memory.ram[0] == first_page && pages._live == full_count);
        assert(!static_cast<unsigned char *>(map(&pages, first_page))[0]);
        assert(static_cast<unsigned char *>(map(&pages, memory.ram[1]))[0] == 0x5a);
#else
        assert(!fwm_warm_reset_supported());
        static_cast<unsigned char *>(map(&pages, first_page))[0] = 0xa5;
        const auto maps_before_reset = pages._maps;
        assert(!fwm_warm_reset(&memory, code, sizeof code));
        assert(!mem_warm_reset(&memory, code, sizeof code));
        assert(pages._maps == maps_before_reset);
        assert(info().phase == fwm_cpp_retained && info().generation == 2);
        assert(static_cast<unsigned char *>(map(&pages, first_page))[0] == 0xa5);
#endif

    checks._release = true;
    checks._invalidate = false;
    const unsigned before_failed_close = pages._releases;
    assert(!mem_release(&memory) && pages._releases == before_failed_close);
    assert(!mem_can_enter(&memory));
    checks._invalidate = true;
    pages._fail_release = 1;
    assert(!mem_release(&memory) && pages._live == 1);
    assert(pages._releases == released_before + full_count);
    assert(info().phase == fwm_cpp_failed && info().published);
    assert(memory.ram[0] == first_page && !memory.prepared && !memory.eptp);
    assert(!mem_can_reset(&memory, false) && !mem_can_reset(&memory, true));
    assert(!mem_publish(&memory) && !mem_retain(&memory));
    assert(memory_drained() != 0);
    pages._fail_release = 0;
    const unsigned invalidated_before_retry = checks._invalidations;
    assert(mem_release(&memory) && !pages._live && !info().published);
    assert(checks._invalidations == invalidated_before_retry);
    const unsigned releases_after = pages._releases;
    assert(mem_release(&memory) && pages._releases == releases_after);
    assert(memory_drained() == 0);
    assert(checks._reentry_checks >= 5);

    // Mapping fails after the backing owner is already published. Report the
    // combined failure so the runner selects full teardown, never warm retain.
    reset_allocator();
    assert(mem_prepare(&memory, &allocation, code, sizeof code, vars, sizeof vars, 36));
    assert(mem_publish(&memory));
    pages._fail_allocate = pages._allocations + 1;
    assert(!fwm_map_mmio_bar(&memory, 0, 0x80000000, 0x200000000, 4096));
    assert(info().phase == fwm_cpp_failed && !mem_can_enter(&memory));
    assert(!mem_retain(&memory) && !mem_publish(&memory));
    assert(mem_release(&memory) && !pages._live);

    // A violated allocator contract remains quarantined. Even a positive
    // external stop callback cannot authorize guessed ownership reclamation.
    reset_allocator();
    pages._duplicate_at = 2;
    assert(!mem_prepare(&memory, &allocation, code, sizeof code, vars, sizeof vars, 36));
    assert(info().phase == fwm_cpp_quarantined && memory.quarantined && pages._live == 1);
    assert(!mem_release(&memory) && !mem_can_reset(&memory, false));
    assert(!pages._releases && memory_drained() != 0);
    // Process teardown owns the mock allocation; no production reclamation is
    // asserted for the quarantined final case.
    {
        // Verify vcpu::attach_hv + fail-closed close() retry when hvcpu_slot::destroy() fails.
        syle::hv host{};
        syle::host_ops hops{};
        assert(host.init_backend<mock_vcpu_backend>(hops) == syle::hv_status::ok);
        syle::hvmem stage2{};
        assert(stage2.init(host, 1u) == syle::hv_status::ok);
        alignas(16) lvs_state qbank{};
        assert(lvs_init(&qbank));
        {
            syle::vcpu vc(3u, qbank, nullptr);
            assert(vc.attach_hv(host, stage2) == syle::hv_status::ok);
            assert(vc.has_hv_cpu() && vc.hv_cpu()->vcpu_id() == 3u && stage2.active_vcpus() == 1u);
            assert(vc.hv_cpu()->bind_pcpu(0u) == syle::hv_status::ok && vc.hv_cpu()->bound_pcpu() == 0);
            mock_vcpu_backend::fail_unbind = true;
            assert(!vc.close());
            assert(vc.has_hv_cpu() && vc.hv_cpu()->quarantined() && stage2.active_vcpus() == 1u);
            assert(qbank.execution == &vc && stage2.destroy(host) == syle::hv_status::busy);
            assert(vc.close());
            assert(!vc.has_hv_cpu() && stage2.active_vcpus() == 0u && !qbank.execution);
        }
        assert(mock_vcpu_backend::inits == 1u && mock_vcpu_backend::destroys == 1u);
        assert(stage2.destroy(host) == syle::hv_status::ok);
        host.shutdown_backend();
    }
    std::puts(
        "memory_lifecycle: original bank, hv service, partial cleanup, region assembly, vCPU admission, MMIO holes, "
        "invalidation retries, retained reset and quarantine PASS");
}
