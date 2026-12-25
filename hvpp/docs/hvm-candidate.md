# HVM / HVCPU phase 1 interim on published M2

> Historical review candidate. See the [current class diagram](hv-classes.md) for the domain and VP interfaces in use today.

This isolated review candidate derives from the HVM v6 consolidation and
targets hv_refactor `fe3993fd36d1ad9ede7067a1992b2c936b514e4d` (tree
`7118a9dede6b090eeb665f552e953db466d23868`). It does not replace
a published gate, include v7/v8 host experiments, or activate MMIO.

| Area | Candidate change |
| --- | --- |
| Managed Stage-2 and CPU slots | `hv::make_vm` constructs one managed resource domain in caller-provided `hvm` storage. It owns the Stage-2 provider, vCPU membership and common initial controls. |
| VM/CPU ownership | Only the upper `vm` that borrowed a view may attach/detach its wrappers or return the view. A foreign `vm` cannot take over that view. While attached the CPU slot stays live. |
| Ordinary scalar PIO | `hvcpu` prepares a port, width, direction, value and ticket. The VM bus responds once; the same CPU completes that instruction. |
| MMIO, string I/O and nesting | Not migrated. Legacy decode/dispatch and nested routing are retained. |

## Lifetime and completion

The management owner serializes setup/teardown. The host provides backing
and runs the firmware; the current firmware entry provisions one HVM only.
To release it, detach the upper CPU wrappers, drain and destroy the lower
CPUs, close the upper mapping view, then unbind it and release the domain.
A failed close or release does not discard those still-owned resources.
No runtime scheduler, device model, new C ABI or separate I/O object in HV.

Only ordinary scalar PIO carries an `hv_io_id`. The ID identifies one CPU
lifetime and one pending request. While pending, the CPU denies entry and
mutation; a foreign or stale ID cannot consume it. A valid reply updates
the input register when needed and advances the instruction on that same
CPU. Synchronous dispatch and retirement count as running for stop/drain.

The VM consumes one typed PIO receipt through M2's `pio_stage` and
`pio_finish`. The receipt preserves the original accumulator for M2's
callbacks. A clean decline consumes the receipt without advancing RIP;
a successful stage publishes only after the sole CPU register commit.
A failed or ambiguous submission/commit remains sticky, and a staged
transaction is discarded instead of published on commit failure. Legacy
bool failure still cannot prove that an I/O had no effect.

The hardware typed path requires the current exit qualification,
instruction length and a backend-confirmed fresh register frame before
offering a scalar receipt. VMX sets that evidence only after its normal
native entry saved the accumulator and all three progress fields
(RIP, RSP and RFLAGS) were read from the current VMCS. A cache hit is not
evidence; without a confirmed frame, there is no device callback or
raw scalar fallback. VMX completes through a dedicated RIP write and
native accumulator update, not the general RIP/RSP/RFLAGS setter.
An unverified frame is a pre-submission failure; an uncertain commit
still takes the published M2 sticky/no-publication path.

## MMIO remains a phase 1 blocker

An EPT exit GPA is not a proof of a complete CPU operand. The next
migration must establish final-data-operand provenance, direction,
address and width, all within a stable translation and exactly one
authorized device mapping and bus aperture. Successful VMREADs alone do
not establish that. Do not create a request ticket or invoke a device in
the new path where this cannot be proven. The retained v4-v6 evidence and
explicit static aperture are prerequisites only. The published M2
MMIO, string I/O and nested dispatch paths are retained. SVM is not newly
implemented here.

## M2 integration

M2's typed bus operations and staged UART/PCI adapters remain in place.
The old v6 boolean scalar adapter is not used to replace them. For
ordinary claimed PIO, the HVM completion is placed between stage and
publish in the same serialized CPU step. The raw scalar fallback stays
on M2's published transaction path. Review and verify this candidate
on its exact derived tree, separately from either former candidate.

`sh hv/tests/hvm_scalar_io.sh` exercises ordinary managed mappings and
scripted exits. It checks owner-only leases, two independent Guest
domains at the same port/GPA, scalar PIO completion, M2's clean decline and
single device publication after CPU commit, unchanged legacy MMIO
behavior, stopping through I/O and teardown retry. This is not
a real-hardware test and does not replace any existing gate.
