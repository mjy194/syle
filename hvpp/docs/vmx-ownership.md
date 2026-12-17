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
