# Phase 6 VMM ownership and contracts

Verified against `bb7b3e8a` before changing the management code. No paths are retired or moved.

| Path | Responsibility |
| --- | --- |
| `include/syle/guest_control.h` | Numeric management ABI shared by kernel and clients |
| `hvpp/vmm.{hpp,cpp}` | Registration, slot admission, handles, execution receipts, lifecycle and retry |
| `hvpp/vm/guest_control.cpp` | Existing single-slot operation checks and backend transitions |
| `krnl/hv_host_*` | Host worker selection, retirement, physical resources and machine wiring |
| `hvpp/tests/multi_vm*.cpp`, `hv/tests/multi_vm.sh` | Host contract tests with injected workers and backends |

## M21 registration and ABI

`SYLE_VM_POOL` implies `SYLE_MULTI_VM` in the public control header. Define both across the build so code outside the header sees the same configuration. `SYLE_MULTI_VM` alone retains the two-slot executor and its alternating fallback. Single-slot calls retain their existing operation numbers.

Register A, B, C in that order while disabled. Each slot has an independent VMM, backend context, service identity, device manager, memory manager and generation. Acquisition runs in registration order. Disable, enable rollback and manager exit unwind in reverse order and stop at the first failure. A failed exit resumes at the last retained slot. A failed prepare consumes a generation even if cleanup fails.

| Slot | CREATE | REAP | First handle | Profile |
| --- | --- | --- | --- | --- |
| A | 16 | 21 | `1` | Existing primary profile and runtime SMP rules |
| B | 26 | 27 | `(1 << 62) + 1` | Ordinary only |
| C | 29 | 30 | `(3 << 61) + 1` | Ordinary, or explicit nested profile when `SYLE_NESTED_VMX` is built |

A and B stop issuing handles before the next slot base. C stops at `INT64_MAX`. Handle operations route by range and check the exact live generation. B and C reject encoded vCPU counts. VMM never infers a nested secondary profile from `SYLE_NESTED_EXTENDED_PROFILE`. Use `REAP(0,0)` for the corresponding slot after a failed create with no returned handle.

## M22 scheduling and recovery

Install `register_pool_executor(execute, context, drain)` after all three registrations. Both callbacks are required. All pool START and STEP operations, including A alone, use the executor. Missing execution support returns `-SYLE_GUEST_ENOTSUP`. `ROUND` (28) still accepts current A and B handles. `ROUND_POOL` (31) accepts handle zero and a nonempty mask of A=1, B=2, C=4. The guard snapshots current running handles after draining workers. An invalid encoding returns `-SYLE_GUEST_EINVAL`. A mismatch with the entire running set returns `-SYLE_GUEST_ESTATE` before dispatch.

The executor receives three resident argument pointers in slot order. Unselected entries are null. Call the supplied step exactly once for each selected slot. A true executor return guarantees worker retirement and result visibility. Missing or duplicate steps fail the round. Errors take precedence over `SYLE_GUEST_POWERED_OFF`, which indicates at least one selected guest shut down. Query individual statuses to identify the affected slots. The legacy powered-off query reports A only.

A false executor return yields `-SYLE_GUEST_EBACKEND` and can leave work in flight. The VMM leaves the receipts and argument array intact. Until drain confirms retirement, later management calls return `-SYLE_GUEST_EBUSY` and teardown cannot free a worker's resources. A timeout can follow partial progress. Check status after drain before issuing new work.

## Evidence boundary

`sh hv/tests/multi_vm.sh` runs ASan/UBSan host tests for the original two-slot mode and the pool with and without nested support. Cases include all seven masks, stale handles after out-of-order reuse, late callbacks, backend failures, independent service registration, reverse-order retry and full re-creation. These tests use injected backends and host threads. They cannot establish kernel scheduling, physical VM migration, nested hardware execution or guest boot success.
