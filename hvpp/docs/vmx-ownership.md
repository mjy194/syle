# VMX ownership and compatibility

| Owner | Responsibility and retained boundary |
| --- | --- |
| `vmx::vcpu` | Bound-core execution, the native register frame and VMCS01. A run turn enters at most once. |
| `vmx::pcpu` | Physical-core registration and VMX session/VMCS transport, including the existing assembly entry. |
| `vmx::nested` | Per-vCPU virtual VMCS12 and entry transaction, VMCS02, EPT02 cache, virtual preemption deadline, reflection and failed-entry state. Hardware-confirmed entry is committed before a locally handled EPT02 refill can hide the exit. |
| `vmx::ept` | Stage-2 table storage and operations; EPT02 composition policy remains private to `nested`. |
| Kernel adapter | Grants the VMCS02 backing page, provides clock and guest-memory callbacks, calls on-core recovery at the existing STEP boundary and retires/free backing in the original teardown phases. |
| VM | Dispatches non-nested exit/device semantics. Advertises VMX only when the nested backend capability binding (or the legacy test handler) is installed. The bounded management STEP ABI is unchanged. |

The VM-side Nested orchestrator and its production source-list entry are
retired. The obsolete C++ instance wrapper in the older VMX nested engine
is removed; its live pure algorithms and the separate legacy C-wrapper ABI
are preserved. Legacy C context accessors now share the compatibility glue
translation unit. The legacy batch type lives beside the VMCS context that
uses it, without a separate header. This does not retire the independent
experimental C/firmware compatibility paths or imply AMD SVM parity.

## Physical consolidation (follow-up)

| Content | Retained physical owner |
| --- | --- |
| VMX session, native transport and physical-core registration | `hv/vmx/pcpu.cpp` |
| Shared C hardware records, field plan and pinned session operations | `hv/vmx/hw/host.h` |
| EPT raw table contract and C++ table owner | `hv/vmx/ept.hpp`, `hv/vmx/ept.cpp` |
| Native assembly entry and frame ABI | `hv/vmx/vmx_entry.S` (unchanged) |

The experimental pre-C++ recipes which already refer to absent pre-migration
sources are not release gates. Current input paths are adjusted without
restoring already-retired implementations.

The nested EPT walker, A/D and sparse composer share one EPT02 implementation
and one C declaration file. The VMCS12 model, operand decoder and virtual
INVEPT declarations/bodies share one separate pure-model unit. The legacy
Nested C bridge now contains its former engine, context layout, instruction
helpers, shadow-EPT, VMCS-state and runtime definitions in one translation
unit. The external C signatures, data sizes and profile-selected fields remain
unchanged; the legacy bridge is still compiled where it was previously used.

The per-core registration, selection and transport implementations now live
beside native session setup in `pcpu.cpp`. The virtual VMCS12 pool, ownership,
entry transaction and timer/dispatch methods live in `nested.cpp`. Physical
VMCS02 capture/programming and EPT01 registered-slot interaction still share
the bound-core hardware unit `vcpu.cpp`; the old catch-all source is retired.
The original spin lock algorithm is shared by one small private hardware
header rather than duplicated across owners.

Binding admission keeps the original pCPU registry lock and validates the
same live session/XSTATE capability. As before, binding acquires the existing
active-vCPU pin before releasing that lock; a capability inquiry does not
acquire a pin. No lock/state is transferred to an upper VM interface.
