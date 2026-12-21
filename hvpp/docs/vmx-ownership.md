# VMX ownership and compatibility

| Owner | Responsibility and retained boundary |
| --- | --- |
| `vmx::vcpu` | Bound-core execution, the native register frame and VMCS01. Dispatches L1 VMX instructions, programs VMCS02, manages EPT02 composition and reflects L2 exits to L1. A run turn enters at most once. |
| `vmx::pcpu` | Physical-core registration and VMX session/VMCS transport, including the existing assembly entry. |
| private `vmx::vcpu::nested_ctx` | Holds the VMCS12 model, entry transaction, VMCS02 bookkeeping, EPT02 cache, virtual preemption deadline and failed-entry state. Commits hardware-confirmed entry before a local EPT02 refill can hide the exit. |
| `vmx::ept` | Owns EPT01 table storage and operations. The vCPU borrows EPT01 translations and permissions when composing EPT02. |
| Kernel adapter | Grants the VMCS02 backing page, provides clock and guest-memory callbacks, calls on-core recovery at the existing STEP boundary and frees the backing page after VMCS02 teardown. |
| VM | Dispatches non-nested exit/device semantics. Advertises VMX only when the nested backend capability binding (or the legacy test handler) is installed. The bounded management STEP ABI is unchanged. |

The VM-side Nested orchestrator and its production source-list entry are
retired. The obsolete C++ instance wrapper in the older VMX nested engine
and the former C compatibility glue translation unit (`vmx_nested_glue.cpp`,
`vmx_nested_types.h`) are both retired. The pure VMCS12 and EPT02 algorithms
remain in `nested_vmx.{h,cpp}` and `nested_ept.{h,cpp}`. The vCPU implements
nested execution and reflection in `vcpu_nested.cpp`. It shares VMCS field
constants and stateless `vmcs_codec` helpers with `vcpu.cpp` through
`vcpu_internal.hpp`.
This does not imply AMD SVM hardware parity.

## Physical consolidation (follow-up)

| Content | Retained physical owner |
| --- | --- |
| VMX session, native transport and physical-core registration | `hv/vmx/pcpu.cpp` (with C `lvh_*` shim bridge in `hv/vmx/pcpu_legacy_session.hpp`) |
| L1 vCPU lifecycle, VMCS/MSR/XSTATE sync and run turn | `hv/vmx/vcpu.cpp` |
| Per-vCPU nested state (`vcpu::nested_ctx`) and execution (`vcpu`), including VMCS02 programming and exit reflection | `hv/vmx/vcpu_nested.cpp` |
| Shared VMCS/MSR constants and stateless `vmcs_codec` helpers (zero friend access) | `hv/vmx/vcpu_internal.hpp` |
| Backend-shared nested L2 entry context (`hv_nested_l2_ctx`) | `hv/backend/l2_ctx.hpp` |
| Shared C hardware records, field plan and pinned session operations | `hv/vmx/hw/host.h` |
| EPT raw table contract and C++ table owner | `hv/vmx/ept.hpp`, `hv/vmx/ept.cpp` |
| Native assembly entry and frame ABI | `hv/vmx/vmx_entry.S` (unchanged) |
| Host test-only VMCS12 & legacy guest-session inspection facades | `hv/vmx/nested_test_facade.hpp`, `hv/vmx/pcpu_legacy_test.hpp` |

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
| `hvpp/hv/vmx/nested/vmx_nested_glue.cpp` | Legacy C Nested VMX bridge, `syle_nested_l1_bank[]`, `vmx_nested_engine_storage`, and `syle_vm_nested_*` wrappers | `vmx::vcpu` and its private `nested_ctx` in `hvpp/hv/vmx/vcpu_nested.cpp`, wired by `krnl/hv_host_nested.cpp` | **Retired** (removed from `hvpp/CMakeLists.txt` and banned by `hv/tests/arch_closure.sh`) |
| `hvpp/hv/vmx/nested/vmx_nested_types.h` | Internal legacy C struct declarations (`nested_l1_context`, `syle_nested_config`, `syle_nested_ops`) consumed exclusively by `vmx_nested_glue.cpp` | `hvpp/hv/backend/l2_ctx.hpp`, `nested_vmx.h`, `nested_ept.h`, and `vmx::vcpu::nested_ctx` | **Retired** (banned by `hv/tests/arch_closure.sh`) |
| `hvpp/hv/vmx/nested/l2_config.hpp` | VMX-local definition of the nested L2 entry context directly included by generic `hvpp/hv/hv.cpp` | `hvpp/hv/backend/l2_ctx.hpp` (`hv_nested_l2_ctx`) | **Relocated** (eliminates `hv.cpp -> vmx/*` reverse include) |
| `syle_vmx_backend_owns_vmcs_page`, `syle_hv_capture_wb_map`, `syle_hv_page_is_wb` | Orphaned `extern "C"` exports and dead static MTRR `.bss` snapshot | `vmx::backend::owns_vmcs_page`, `vmx::mtrr_snapshot` | **Retired** (zero remaining callers) |
| `vmx::backend::nested_vmcs_*` (17 wrappers) | Untyped VMCS12 access, including four callbacks used in production L2 exit reflection | Private `vcpu::vmcs12_*_cb` callbacks for reflection and `nested_test_facade` for direct test access | **Retired from production facade** |

`vcpu::handle_l2_exit` passes `vmcs12_peek_cb`, `vmcs12_exit_store_cb`,
`vmcs12_current_gpa_cb` and `vmcs12_return_from_l2_cb` to `vcpu::reflect_l2`.
The host test facade in `nested_test_facade.hpp` references these same
four private callbacks.

The per-core registration, selection and transport implementations now live
beside native session setup in `pcpu.cpp`, with legacy `lvh_*` C shims
isolated behind `pcpu_legacy_session.hpp` (and test-only guest session
helpers behind `pcpu_legacy_test.hpp`).

In `vcpu_nested.cpp`, `nested_ctx` tracks VMCS12 slot ownership, the pending
entry and the timer deadline. The enclosing `vcpu` dispatches L1 instructions
in `handle_l1_instruction`, programs VMCS02 in `sync_l2_call`, captures L2
state in `capture_exit` and reflects exits to L1 in `reflect_l2`.

`ept.cpp` owns the EPT01 registry slots, lifecycle and edit/execute exclusion.
The vCPU retains only an attachment and a scoped run permit, and the EPT02
walker borrows EPT01 translation/permissions within that turn. The vCPU
still owns EPT02 composition policy; HVM owns the shared EPT01 lifecycle.
The original spin lock algorithm is shared by one small private hardware
header rather than duplicated across owners.

Binding admission keeps the original pCPU registry lock and validates the
same live session/XSTATE capability. As before, binding acquires the existing
active-vCPU pin before releasing that lock; a capability inquiry does not
acquire a pin. The short-lived `pcpu::bound` releases it on failure, or hands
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

The VMX backend has three roles: pCPU, vCPU and EPT. The nested context
is strictly vCPU-private; its software VMCS12 model, owned EPT02 policy
records, pending-entry state and deadline do not select a pCPU or enter
a Guest. The vCPU drives all hardware VMCS02 accesses and execution,
interprets/revalidates exits and reflects them. The internal assembly
adapter's opaque attachment now identifies the owning vCPU. The kernel
continues to provide the distinct VMCS02 physical backing and teardown.
EPT01 remains the shared HVM-memory space, not a per-vCPU address map.
