#ifndef SYLE_NESTED_VMX_H
#define SYLE_NESTED_VMX_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include <stdbool.h>
#define NVMX_REVISION UINT32_C(0x53594c)
#define NVMX_FIELDS 128
#define NVMX_NONE UINT64_MAX

#define SYLE_VMX_NESTED_DEFAULT_TIMER_SHIFT 4u

/* Pure capability configuration for synthesizing virtual Intel VMX MSRs (0x480..0x492). */
struct vmx_nested_caps_config {
        bool windows_profile;
        bool pmu_available;
        bool secondary_tsc_scaling;
        bool vmx_timer_enabled;
        uint32_t timer_shift;
        uint64_t extra_cr4;
};

/* Pure VMX nested MSR helpers (zero host-global dependency). */
bool vmx_nested_msr_supported(uint32_t msr);
bool vmx_nested_capability_msr(uint32_t msr, const struct vmx_nested_caps_config *cfg, uint64_t *value);

/* Pure N0 model only. No instruction decoder, hardware VMCS or host pointers. */
enum nvmx_op { NVMX_ON,NVMX_OFF,NVMX_PTRLD,NVMX_PTRST,NVMX_CLEAR,
               NVMX_READ,NVMX_WRITE,NVMX_LAUNCH,NVMX_RESUME,NVMX_INVEPT,NVMX_INVVPID };
enum nvmx_status { NVMX_SUCCESS,NVMX_FAIL_INVALID,NVMX_FAIL_VALID,
                   NVMX_FAULT_UD,NVMX_FAULT_GP,NVMX_UNSUPPORTED,NVMX_ENTRY_REQUEST };
struct nvmx_result { enum nvmx_status status; uint32_t error; uint64_t flags,value; };
struct nvmx_request {
    enum nvmx_op op;
    uint64_t operand,field,value,flags;
    uint32_t region_revision;
    /* Adapter must establish CPL/CR4/memory-fault ordering before calling. */
};
struct nvmx {
    uint64_t on_region,vmcs_region,current;
    uint64_t fields[NVMX_FIELDS];
    unsigned physical_bits;
    bool root,launched,prepared,running,initialized,active,poisoned;
};
bool nvmx_init(struct nvmx *s,uint64_t on_region,uint64_t vmcs_region,unsigned physical_bits);
struct nvmx_result nvmx_execute(struct nvmx *s,struct nvmx_request r);
/* Prepared entry is NOT successful VMLAUNCH. Only a validated N1 hardware
 * entry may commit it. Early VMfail uses 7/8; guest-state failure is a separate
 * future exit-reflection path and must not call this as VMfail. */
/* Monitor-only read of whitelisted model data, including during prepare. */
bool nvmx_peek(const struct nvmx *s,uint64_t field,uint64_t *value);
struct nvmx_result nvmx_invept_result(struct nvmx *s,bool valid,uint64_t flags);
bool nvmx_failed_entry_finish(struct nvmx *s,uint64_t reason,uint64_t qualification);
bool nvmx_failed_entry_reflect(struct nvmx *s,uint64_t reason,uint64_t qualification);
/* Bind an inactive, cleared VMCS12 region. Only field values come from
 * guest RAM; all lifecycle and physical ownership state stays in L0. */
bool nvmx_bind_cleared(struct nvmx *,uint64_t region,const uint64_t *saved_fields);
bool nvmx_entry_commit(struct nvmx *s);
bool nvmx_entry_cancel(struct nvmx *s);
struct nvmx_result nvmx_entry_fail(struct nvmx *s,uint32_t error,uint64_t flags);
/* N0 test/adapter lifecycle hook, not yet full architectural exit reflection. */
bool nvmx_exit_snapshot(struct nvmx *s,const uint64_t *fields,const uint64_t *values,unsigned count);
bool nvmx_exit_store(struct nvmx *s,uint64_t field,uint64_t value);
bool nvmx_return_from_l2(struct nvmx *s);

enum nested_local_invept_status {
    NESTED_LOCAL_INVEPT_OK,
    NESTED_LOCAL_INVEPT_INVALID28,
    NESTED_LOCAL_INVEPT_UNSUPPORTED
};
/* Pure classification for the advertised single-context (type 1) profile.
 * EPT capability contract: WB only, four-level only, AD disabled; UC/AD1/
 * five-level EPTP are INVALID28 here, not universally invalid on every CPU.
 * No memory reads, invalidation, ownership lookup or hardware side effects.
 * maxphys is the advertised guest physical width, restricted to 12..48;
 * out-of-range caller configuration returns UNSUPPORTED, not guest error28.
 * OK admits arbitrary aligned roots, including zero and roots without backing:
 * INVEPT invalidates translations; it does not walk the supplied EPT.
 * UNSUPPORTED must remain a monitor policy stop, never fabricated VMfail(28).
 * Caller separately enforces instruction privilege/operand fault ordering. */
enum nested_local_invept_status nested_local_invept_check(
    uint64_t type,uint64_t eptp,uint64_t descriptor_high,unsigned maxphys);
/* Explicit profile additionally advertising all-context (type 2). Type 2
 * ignores the entire low descriptor qword; high != 0 remains a policy stop.
 * Invalid monitor maxphys remains UNSUPPORTED for either advertised type.
 * The original single-context checker above retains its old contract. */
enum nested_local_invept_status nested_local_invept_check_allcontexts(
    uint64_t type,uint64_t eptp,uint64_t descriptor_high,unsigned maxphys);

#include <stddef.h>


struct nested_operand {
    enum nvmx_op op;
    uint64_t ea;
    uint8_t length,regA,regB;
    bool memory;
};
/* Restricted long-mode decoder, 48-bit canonical addresses, no wrapping EA
 * arithmetic, no cross-page m64/m128. GPRs are architectural encoding order.
 * regA = READ destination / WRITE value (ModRM r/m); regB = field (reg).
 * INVEPT returns regB = type register and a 16-byte memory operand;
 * decoder does not require alignment (an adapter may impose stricter scope).
 * Unused reg indices = 0xff. Failure leaves output untouched. This does not
 * translate memory or implement privilege/fault ordering. */
bool nested_decode_operand(const uint8_t *code,size_t available,uint64_t rip,
                           const uint64_t gpr[16],uint32_t expected_reason,
                           struct nested_operand *out);

/* Cross-check Intel VM-exit memory instruction info. Undefined bits ignored;
 * qualification already includes next RIP for RIP-relative operands. */
static inline bool nested_memory_exit_matches(uint64_t info,uint64_t qualification,
    const uint64_t gpr[16],uint64_t decoded_ea) {
    if(((info>>7)&7)!=2) return false; /* 64-bit address size */
    unsigned segment=(info>>15)&7;
    if(segment!=2&&segment!=3) return false; /* flat SS/DS only */
    uint64_t ea=qualification;
    if(!(info&(UINT64_C(1)<<27))) ea+=gpr[(info>>23)&15];
    if(!(info&(UINT64_C(1)<<22))) ea+=gpr[(info>>18)&15]<<(info&3);
    return ea==decoded_ea;
}

#ifdef __cplusplus
}
#endif
#endif
