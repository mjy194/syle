#ifndef SYLE_NESTED_EPT_H
#define SYLE_NESTED_EPT_H
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pure four-level/WB EPT12 walker and EPT02 composition planner.
 * Never casts an L1 GPA to a host pointer and never installs an EPT entry.
 * These legacy/policy APIs exclude A/D (explicit opt-in is declared below).
 * No execute-only, #VE, MBEC or physical addresses >= 2^48.
 * The legacy wrapper remains strict 4K-only; explicit policy enables PS leaves. */
enum nested_ept_status {
    NESTED_EPT_OK,
    NESTED_EPT_L1_DENIED,
    NESTED_EPT_L0_BACKING_DENIED,
    NESTED_EPT_MALFORMED_UNSUPPORTED,
    /* Returned only by the explicit classified API. */
    NESTED_EPT_MISCONFIG,
    NESTED_EPT_UNSUPPORTED
};
struct nested_ept_result {
    enum nested_ept_status status;
    uint64_t l1_gpa, hpa;
    uint8_t effective12, effective02;
    bool leaf_resolved;
    bool memory_explicit,ignore_pat;
    uint8_t leaf_type,walk_type;
};
/* Resolve one whole guest-physical page only through an L0-owned-RAM map.
 * page_gpa and returned page_hpa are page bases. A true result supplies
 * permissions even if need is not allowed; the walker enforces permissions.
 * false means no usable L0 backing. For table reads the returned pointer
 * must refer to an entire, readable, 4096-aligned owned RAM page. Leaf
 * pointers may be NULL; the walker neither dereferences nor returns them.
 * The caller must keep table contents and the ownership map stable for a walk.
 * need is R=1 for a table and the requested access (1/2/4) for leaf backing. */
typedef bool (*nested_ept_resolve_fn)(void *context, uint64_t page_gpa,
    uint8_t need, uint64_t *page_hpa, const uint64_t **page_pointer,
    uint8_t *perm01);
struct nested_ept_policy {
    unsigned maxphys; /* 12..48; bounds guest/table/backing physical addresses */
    bool allow_2m,allow_1g;
};
/* Large EPT12 leaves only select an L1 4K backing page. Every requested
 * address resolves that page through L0; no contiguous EPT02 huge mapping or
 * permission guarantee is inferred for the rest of the large-page range. */
struct nested_ept_result nested_ept_walk_policy(uint64_t eptp12,uint64_t l2_gpa,
    uint8_t access,nested_ept_resolve_fn resolve,void *context,
    const struct nested_ept_policy *policy);
/* Explicit architectural AD0 inherited-bit mode: EPTP must have AD=0
 * (low 0x1e). Entry bits 8/9 are ignored at every level, including nonleaf D.
 * No writes or A/D trace are produced. Other legality/policy checks remain.
 * Strict old walk/policy APIs intentionally keep rejecting those bits. */
struct nested_ept_result nested_ept_walk_ad0_ignored(uint64_t eptp12,uint64_t l2_gpa,
    uint8_t access,nested_ept_resolve_fn resolve,void *context,
    const struct nested_ept_policy *policy);
/* Explicit memory-type parsing, AD0 inherited A/D bits ignored. Legal
 * UC/WB EPTP and leaf UC/WC/WT/WP/WB are decoded, not hardware-admitted.
 * The caller must apply an independent physical-memory/cache policy. */
struct nested_ept_result nested_ept_walk_memory(uint64_t eptp12,uint64_t l2_gpa,
    uint8_t access,nested_ept_resolve_fn resolve,void *context,
    const struct nested_ept_policy *policy);
struct nested_ept_result nested_ept_walk(uint64_t eptp12, uint64_t l2_gpa,
    uint8_t access, nested_ept_resolve_fn resolve, void *context);
/* Explicit conservative architectural fault classification, WB/AD0 subset.
 * MISCONFIG only for verified structural architectural violations. Legal
 * but unimplemented features, unknown fields and invalid API/EPTP inputs
 * return UNSUPPORTED; the caller must not reflect those as reason 49.
 * Policy flags express implementation support, NOT advertised virtual CPU
 * capabilities. In particular execute-only/disabled large pages are not
 * declared architectural misconfigurations by this API.
 * AD0 A/D bits and PT bit7 are ignored. Old APIs remain strict/unchanged. */
struct nested_ept_result nested_ept_walk_classified(uint64_t eptp12,uint64_t l2_gpa,
    uint8_t access,nested_ept_resolve_fn resolve,void *context,
    const struct nested_ept_policy *policy);
struct nested_ept_result nested_ept_walk_memory_classified(uint64_t eptp12,uint64_t l2_gpa,
    uint8_t access,nested_ept_resolve_fn resolve,void *context,
    const struct nested_ept_policy *policy);
/* Bounded three-repair diagnostic sequencing, separate from architectural
 * INVEPT validity. Shared sparse tests have a different checkpoint sequence. */
static inline bool nested_misconfig_repair_pending(unsigned invalidations,unsigned exits) {
    return invalidations<3 && exits==invalidations+1;
}
/* Restricted virtual single-context INVEPT descriptor classification. */
enum nested_invept_status { NESTED_INVEPT_VALID, NESTED_INVEPT_INVALID, NESTED_INVEPT_UNSUPPORTED };
static inline enum nested_invept_status nested_invept_check(uint64_t type,uint64_t eptp,uint64_t reserved) {
    if(type!=1||reserved||(eptp&4095)!=0x1e||(eptp>>48)) return NESTED_INVEPT_INVALID;
    return eptp==0x1001e?NESTED_INVEPT_VALID:NESTED_INVEPT_UNSUPPORTED;
}


struct nested_ept_ad_entry {
    uint64_t entry_gpa,raw,table_hpa;
    bool leaf;
};
struct nested_ept_ad_trace {
    unsigned count,maxphys,leaf_level;
    struct nested_ept_ad_entry entries[4];
};
/* Only WB/four-level/EPTP.AD=1 (low bits 0x5e). Reuses the policy walker,
 * including optional 2M/1G leaves. Success publishes trace; failure clears it.
 * No writeback during walk. L0-owned map and EPT12 tables must stay stable. */
struct nested_ept_result nested_ept_ad_walk(uint64_t eptp12,uint64_t l2_gpa,
    uint8_t access,nested_ept_resolve_fn resolve,void *context,
    const struct nested_ept_policy *policy,struct nested_ept_ad_trace *trace);
/* Explicit mutable owned-page resolver, not a const cast. Returns an entire
 * writable 4K RAM page with trusted host view and EPT01 permissions. */
typedef bool (*nested_ept_mutable_resolve_fn)(void *context,uint64_t page_gpa,
    uint8_t need,uint64_t *page_hpa,uint64_t **whole_page,uint8_t *perm01);
/* Validate ALL entries/pointers/HPA/permissions and non-A/D identities before
 * writing anything. Require R+W EPT01 for every table page. Dirty requires W
 * permission throughout EPT12. Then set A on all levels and D on the leaf
 * only when dirty; preserve A/D already observed in the original trace.
 * Callers serialize against guest table mutation. No rollback/concurrency
 * protocol: after prevalidation writes cannot fail for trusted owned RAM.
 * A false return performs no writes. This does not emulate failed-walk A
 * side effects, execute-only mappings, or hardware EPT02 A/D management. */
bool nested_ept_ad_update(const struct nested_ept_ad_trace *trace,bool dirty,
    nested_ept_mutable_resolve_fn resolve,void *context);
/* Deterministic failed-walk A policy: OK gives full trace; L1_DENIED gives
 * validated present entries preceding a nonpresent terminal (count 0..3,
 * leaf_level=0), or a full legal permission-denied path. The nonpresent entry
 * is excluded. MALFORMED/L0 failure still clears trace and is not reflected.
 * This is a chosen permitted subset, not exact microarchitectural A timing. */
struct nested_ept_result nested_ept_ad_walk_prefix(uint64_t eptp12,uint64_t l2_gpa,
    uint8_t access,nested_ept_resolve_fn resolve,void *context,
    const struct nested_ept_policy *policy,struct nested_ept_ad_trace *trace);
/* Strictly OR A on all validated present-prefix entries; never newly set D.
 * Current D is preserved (not resurrected from old trace if cleared).
 * Empty valid prefix succeeds without resolving/writing. Same serialization
 * and full prevalidation/no partial writes contract as the full updater. */
bool nested_ept_ad_update_prefix(const struct nested_ept_ad_trace *trace,
    nested_ept_mutable_resolve_fn resolve,void *context);

struct nested_sparse_page { uint64_t hpa; void *view; };
struct nested_sparse_ops {
    bool (*alloc)(void *context,struct nested_sparse_page *page);
    bool (*free)(void *context,struct nested_sparse_page page);
    bool (*flush)(void *context,uint64_t eptp);
};
/* Trusted immutable lease binding: admission must validate owned HPA and
 * pinned epoch/current cache state, not merely trust EPT12 type fields.
 * Called for all typed-mode mappings on fill and cache use; cannot mutate
 * or re-enter this tree. Bindings cannot change while leaves remain cached. */
typedef bool (*nested_sparse_typed_admit_fn)(void *context,const struct nested_ept_result *resolved);
struct nested_sparse_node;
struct nested_sparse_leaf;
struct nested_ept_sparse {
    struct nested_sparse_ops ops;
    void *context;
    struct nested_sparse_node *root,*nodes;
    struct nested_sparse_leaf *leaves;
    struct nested_sparse_page retained_pages[2];
    uint8_t retained_count;
    uint64_t eptp,generation,fill_count;
    unsigned maxphys;
    bool poisoned,hardware_ad;
    nested_sparse_typed_admit_fn typed_admit;
    void *typed_context;
    bool typed_atomic_uc; /* only explicit fixed-UC AD1 admission setter */
    bool typed_allow_pat,typed_allow_wt;
};
enum nested_sparse_fill {
    NESTED_SPARSE_OK, NESTED_SPARSE_INVALID, NESTED_SPARSE_OOM,
    NESTED_SPARSE_EXISTS, NESTED_SPARSE_POISONED, NESTED_SPARSE_FLUSH_FAILED
};
enum nested_sparse_lookup {
    NESTED_SPARSE_HIT, NESTED_SPARSE_MISS,
    NESTED_SPARSE_BAD_LOOKUP, NESTED_SPARSE_LOOKUP_POISONED
};
/* Trusted allocator contract: every successful allocation owns a distinct
 * live 4K RAM page, with a unique HPA and nonaliasing aligned CPU view.
 * free returns false when a page cannot yet be released; unfreed pages
 * remain owned by the tree (in nodes/leaves/retained_pages) with poisoned=true
 * until a subsequent destroy succeeds. Failed alloc transfers no ownership.
 * No allocator page may alias external guest/backing pages or another tree's
 * pages. The core validates alignment/width; uniqueness is the allocator's duty.
 * Caller serializes all operations and stops guest execution during edits.
 * init requires a fresh/uninitialized object; reinitializing a live or
 * poisoned/retaining tree is forbidden. There are no fixed GPA windows or
 * node-count arrays. */
/* init flushes the empty EPTP to invalidate any prior use of its root HPA.
 * On flush failure or rollback free failure, returns false with poisoned owned
 * pages (including retained_pages): call destroy to retry invalidation/freeing.
 * Failed init with poisoned/retained pages must not be abandoned. */
bool nested_ept_sparse_init(struct nested_ept_sparse *tree,
    const struct nested_sparse_ops *ops,void *context,unsigned maxphys);
/* Caller gates hardware EPT A/D capability before selecting this mode. */
bool nested_ept_sparse_init_mode(struct nested_ept_sparse *tree,
    const struct nested_sparse_ops *ops,void *context,unsigned maxphys,bool hardware_ad);
/* One-time opt-in, fresh generation1 with no leaf ever installed. Callback
 * stays configured across resets; refresh its lease bindings only after a
 * successful reset removed all leaves. Explicit WB walk, IPAT1, WB/UC leaves
 * only. UC requires hardware A/D off and cannot use write tracking. */
/* Separate fixed UC AD1 opt-in; legacy setters remain WB-only under AD1. */
bool nested_ept_sparse_set_typed_admission_atomic_uc(struct nested_ept_sparse *,nested_sparse_typed_admit_fn,void *);
bool nested_ept_sparse_set_typed_admission_wt(struct nested_ept_sparse *,nested_sparse_typed_admit_fn,void *);
bool nested_ept_sparse_set_typed_admission_pat(struct nested_ept_sparse *,nested_sparse_typed_admit_fn,void *);
bool nested_ept_sparse_set_typed_admission(struct nested_ept_sparse *tree,
    nested_sparse_typed_admit_fn admit,void *context);
enum nested_sparse_fill nested_ept_sparse_fill_tracked(struct nested_ept_sparse *tree,
    uint64_t page_gpa,const struct nested_ept_result *resolved,bool trap_write);
/* These validate the owned hardware path; false leaves query output unchanged.
 * Promote requires a tracked writable mapping. Flush failure poisons/retains
 * all ownership and tracking. Caller stops guest execution during edits. */
bool nested_ept_sparse_query_tracking(const struct nested_ept_sparse *tree,
    uint64_t exact_gpa,bool *tracked);
bool nested_ept_sparse_promote_write(struct nested_ept_sparse *tree,uint64_t exact_gpa);
enum nested_sparse_fill nested_ept_sparse_fill(struct nested_ept_sparse *tree,
    uint64_t page_gpa,const struct nested_ept_result *resolved);
/* Narrow a successful read-walk to an actual access mask. Existing L0
 * backing failures/malformed results remain failures, never L1 denials. */
struct nested_ept_result nested_sparse_walk_access(struct nested_ept_result result,uint8_t access);
/* Cached metadata plus owned EPT02 path consistency check: no EPT12 walk
 * or external resolver during lookup. A tampered path returns BAD_LOOKUP.
 * access is a nonzero mask 1..7; EVERY requested bit must be permitted.
 * One address only: a range spanning pages requires separate lookups. */
enum nested_sparse_lookup nested_ept_sparse_lookup(const struct nested_ept_sparse *tree,
    uint64_t exact_gpa,uint8_t access,struct nested_ept_result *result);
/* Root/EPTP stable across reset. Epoch starts at 1 and changes only on
 * successful reset; fill_count counts successful fills in the current epoch.
 * Flush failure poisons and retains all ownership. Poison cannot reset/fill;
 * only destroy may retry flushing. Caller clears hardware VMCS references
 * before destroy. No freeing on failed destroy. */
bool nested_ept_sparse_reset(struct nested_ept_sparse *tree);
/* Called after successful local flush while all nodes remain owned. A false
 * receipt commit poisons/retains the entire tree; retry requires another flush.
 * Caller has stopped execution and revoked every refill/VMCS reference. */
typedef bool (*nested_sparse_retire_fn)(void *context,const struct nested_ept_sparse *);
/* Exact receipt after root clear and flush, before freeing anything or
 * changing generation. Use this API when lower-page retirement requires a
 * post-flush receipt; a context transaction reset notification is too late.
 * Success frees lower nodes/leaves, retains root/EPTP, then advances generation. */
bool nested_ept_sparse_reset_guarded(struct nested_ept_sparse *,nested_sparse_retire_fn,void *);
bool nested_ept_sparse_destroy_guarded(struct nested_ept_sparse *,nested_sparse_retire_fn,void *);
bool nested_ept_sparse_destroy(struct nested_ept_sparse *tree);

#ifdef __cplusplus
}
#endif
#endif
