# VMX ownership and compatibility

| Owner | Responsibility and retained boundary |
| --- | --- |
| `vmx::vp` | Bound-core execution, the native register frame and VMCS01. Dispatches L1 VMX instructions, programs VMCS02, manages EPT02 composition and reflects L2 exits to L1. A run turn enters at most once. |
| `vmx::session` | Physical-core registration and VMX session/VMCS transport, including the existing assembly entry. |
| private `vmx::vp::nested_ctx` | Holds the VMCS12 model, entry transaction, VMCS02 bookkeeping, EPT02 cache, virtual preemption deadline and failed-entry state. Commits hardware-confirmed entry before a local EPT02 refill can hide the exit. |
| `vmx::ept` | Owns EPT01 table storage and operations. The vCPU borrows EPT01 translations and permissions when composing EPT02. |
| Kernel adapter | Grants the VMCS02 backing page, provides clock and guest-memory callbacks, calls on-core recovery at the existing STEP boundary and frees the backing page after VMCS02 teardown. |
| VM | Dispatches non-nested exit/device semantics. Advertises VMX only when the nested backend capability binding (or the legacy test handler) is installed. The bounded management STEP ABI is unchanged. |

The VM-side Nested orchestrator and its production source-list entry are
retired. The obsolete C++ instance wrapper in the older VMX nested engine
and the former C compatibility glue translation unit (`vmx_nested_glue.cpp`,
`vmx_nested_types.h`) are both retired. The pure VMCS12 and EPT02 algorithms
remain in `nested_vmx.{h,cpp}` and `nested_ept.{h,cpp}`. The vCPU implements
nested execution and reflection in `vp_nested.cpp`. It shares VMCS field
constants and stateless `vmcs_codec` helpers with `vp.cpp` through
`vp_internal.hpp`.
This does not imply AMD SVM hardware parity.

## Physical consolidation (follow-up)

| Content | Retained physical owner |
| --- | --- |
| VMX context, native transport and physical-core registration | `hvpp/hv/vmx/session.cpp` |
| L1 vCPU lifecycle, VMCS/MSR/XSTATE sync and run turn | `hvpp/hv/vmx/vp.cpp` |
| Per-vCPU nested state (`vp::nested_ctx`) and execution (`vp`), including VMCS02 programming and exit reflection | `hvpp/hv/vmx/vp_nested.cpp` |
| Shared VMCS/MSR constants and stateless `vmcs_codec` helpers (zero friend access) | `hvpp/hv/vmx/vp_internal.hpp` |
| Backend-shared nested L2 entry context (`hv_nested_l2_ctx`) | `hvpp/hv/backend/l2_ctx.hpp` |
| VMX state (`vmx_ctx`) and lifetime-bound operation providers (`vmx_session`) | `hvpp/hv/vmx/hw/vmx_ctx.hpp` |
| EPT raw table contract and C++ table owner | `hvpp/hv/vmx/ept.hpp`, `hvpp/hv/vmx/ept.cpp` |
| Native assembly entry and frame ABI | `hvpp/hv/vmx/vmx_entry.S` (unchanged) |
| Host test-only VMCS12 inspection facade | `hvpp/hv/vmx/nested_test_facade.hpp` |

The experimental pre-C++ recipes which already refer to absent pre-migration
sources are not release gates. Current input paths are adjusted without
restoring already-retired implementations.

The nested EPT walker, A/D and sparse composer share one EPT02 implementation
and one C declaration file. The VMCS12 model, operand decoder and virtual
INVEPT declarations/bodies share one separate pure-model unit. The formal
nested MSR callback lives beside its vCPU and calls the pure capability model
in `nested_vmx.cpp`. The ordinary VMX STEP fixture proves the formal MSR route
without linking any legacy glue.

### Verified Nested Glue Retirement Table

`krnl/hv_host_nested.cpp` attaches platform services to each VMX vCPU
through `vmx::backend::attach_nested` and retains a typed
`vmx::backend::nested_handle`. The legacy compatibility bridge has no
remaining callers in `hvpp/`, `krnl/`, `efi/`, `host/` or `experiments/`.

| Path / Symbol | Previous Role | Verified Replacement / Owner | Status |
| --- | --- | --- | --- |
| `hvpp/hv/vmx/nested/vmx_nested_glue.cpp` | Legacy C Nested VMX bridge, `syle_nested_l1_bank[]`, `vmx_nested_engine_storage`, and `syle_vm_nested_*` wrappers | `vmx::vp` and its private `nested_ctx` in `hvpp/hv/vmx/vp_nested.cpp`, wired by `krnl/hv_host_nested.cpp` | **Retired** (removed from `hvpp/CMakeLists.txt` and banned by `hv/tests/arch_closure.sh`) |
| `hvpp/hv/vmx/nested/vmx_nested_types.h` | Internal legacy C struct declarations (`nested_l1_context`, `syle_nested_config`, `syle_nested_ops`) consumed exclusively by `vmx_nested_glue.cpp` | `hvpp/hv/backend/l2_ctx.hpp`, `nested_vmx.h`, `nested_ept.h`, and `vmx::vp::nested_ctx` | **Retired** (banned by `hv/tests/arch_closure.sh`) |
| `hvpp/hv/vmx/nested/l2_config.hpp` | VMX-local definition of the nested L2 entry context directly included by generic `hvpp/hv/hv.cpp` | `hvpp/hv/backend/l2_ctx.hpp` (`hv_nested_l2_ctx`) | **Relocated** (eliminates `hv.cpp -> vmx/*` reverse include) |
| `syle_vmx_backend_owns_vmcs_page`, `syle_hv_capture_wb_map`, `syle_hv_page_is_wb` | Orphaned `extern "C"` exports and dead static MTRR `.bss` snapshot | `vmx::backend::owns_vmcs_page`, `vmx::mtrr_snapshot` | **Retired** (zero remaining callers) |
| `vmx::backend::nested_vmcs_*` (17 wrappers) | Untyped VMCS12 access, including four callbacks used in production L2 exit reflection | Private `vp::vmcs12_*_cb` callbacks for reflection and `nested_test_facade` for direct test access | **Retired from production facade** |

`vp::handle_l2_exit` passes `vmcs12_peek_cb`, `vmcs12_exit_store_cb`,
`vmcs12_current_gpa_cb` and `vmcs12_return_from_l2_cb` to `vp::reflect_l2`.
The host test facade in `nested_test_facade.hpp` references these same
four private callbacks.

The per-core registration, selection, transport, and lifecycle operations now
live directly in `session.cpp`/`session.hpp`.

In `vp_nested.cpp`, `nested_ctx` tracks VMCS12 slot ownership, the pending
entry and the timer deadline. The enclosing `vp` dispatches L1 instructions
in `handle_l1_instruction`, programs VMCS02 in `sync_l2_call`, captures L2
state in `capture_exit` and reflects exits to L1 in `reflect_l2`.

`ept.cpp` owns the EPT01 registry slots, lifecycle and edit/execute exclusion.
The vCPU retains only an attachment and a scoped run permit, and the EPT02
walker borrows EPT01 translation/permissions within that turn. The vCPU
owns EPT02 composition policy. The domain's private `slat` controls the shared EPT01 lifecycle.
The original spin lock algorithm is shared by one small private hardware
header rather than duplicated across owners.

Binding admission keeps the original pCPU registry lock and validates the
same live session/XSTATE capability. As before, binding acquires the existing
active-vCPU pin before releasing that lock; a capability inquiry does not
acquire a pin. The short-lived `session::bound` releases it on failure, or hands
it to the existing bound-vCPU lifetime after a successful bind. No lock/state is transferred to an upper VM interface.

## Current-VMCS and entry boundary

A bound vCPU pin is still a lifetime/ownership claim, not evidence that a VMCS
is current. The run turn receives a private current-target receipt only
after the existing load/select succeeds. A later selection through that
operation invalidates every older receipt. Preparation writes the existing
typed entry-event group, invalidates the receipt on failure, and the
transport consumes it once. The receipt never changes or clears hardware
ownership and never crosses the vCPU turn.

The native ABI distinguishes its setup-write rejection (status 2) from
VMfail (status 0). A successful transport return alone is not a successful
guest entry. After restoring host transactional state, a fresh VM-exit
reason distinguishes successful guest entry from entry-failure VM-exit.
The native wrapper's pre-assembly rejection and status 2 stay host faults:
neither can trigger virtual VMfail or advance L1 RIP. Host MSR/XSTATE
cleanup and STEP's existing drain/cancel still run. Only confirmed native
VMfail or the borrowed bool transport's existing rejection sets the legacy
STEP rejection flag. That compatibility bool cannot report a false subtype;
the sole-vCPU test transport without a current-reader cannot attest outside
mutation. No generalized VMCS patch API or automatic recovery/re-entry was
added. The VMCS02 clear/load/reselection and the ordered exit-field reads
are pCPU transport operations. The vCPU still picks the target and restore
points, owns VMCS02 bookkeeping, confirms L2 entry before reading later
fields, and alone interprets capture for EPT02 refill or reflection.

The VMX backend splits work across `vmx::session`, `vmx::vp` and `vmx::ept`. The nested context
is strictly vCPU-private; its software VMCS12 model, owned EPT02 policy
records, pending-entry state and deadline do not select a pCPU or enter
a Guest. The vCPU drives all hardware VMCS02 accesses and execution,
interprets/revalidates exits and reflects them. The internal assembly
adapter's opaque attachment now identifies the owning vCPU. The kernel
continues to provide the distinct VMCS02 physical backing and teardown.
All member VPs share the domain's EPT01 address space.
