# Static MMIO aperture: full-width route and topology lifetime

> Historical candidate. See the [current VM design](vm-design.md) for bus and membership ownership.

Increment on v4 tree `dd3a1aa6471ef7b97a8e66aa108994dcad34ec00`. This is
a VM prerequisite, not a production MMIO migration. No default dispatch,
VMX/SVM policy, nested path or M2 publication rule is enabled here.

## Admission and lifetime

The management owner explicitly registers an emulated MMIO-only device and
its lifecycle, then marks a range with `bus::register_static_mmio`. Static
entries are not used by the old MMIO dispatcher. No implicit or passthrough
bus binding is accepted for the scoped route. This is a declaration by a
trusted device owner; function pointers are not a sandbox. Backing context
and operations must stay resident until successful removal/close, as with
existing non-owning device registration. Lifecycle unregistration must
follow route unregistration.

`vm::with_static_mmio` borrows a single managed Guest's topology for a single
synchronous callback. It checks the attached hardware CPU and one active
hardware CPU, a valid width fully within one page, and one static route
covering the **whole** request. The whole registered aperture must belong to
one published trapped MMIO region. The vendor-neutral MMU must report no
ordinary memory mapping for the access page. Adjacent routes do not combine.

An atomic per-VM gate makes the borrow and supported mapping/route/lifecycle
edits mutually exclusive through the entire callback, including device
publication after CPU completion. The gate does not change the existing
serialization requirement for configuration writers, nor does it serialize
arbitrary out-of-band device state changes. VM/VMM and Mach resource
teardown take the same gate before beginning resource callbacks.

The v6 follow-up also takes the owning HVM's nonblocking membership guard
after the VM aperture gate, **before** checking the active count, slot and
VM attachment. Direct HVM creation/destruction, domain close, and VM
attachment/detachment or MMU ownership changes use that same membership
guard. Both guards stay held until the callback completes and are never
waited on. This makes the single active CPU an invariant of the scope, not
an admission-time sample. It does not give a caller of raw CPU lookup a
lifetime lease or change the caller's serialized vCPU step requirement.

There is no exposed raw route pointer or early-release operation. The
callback owns the synchronous
operation and may invoke the bound device once; its reference may not
escape. It must finish or terminate the operation before returning. The
borrow alone neither retires a CPU instruction nor makes boolean device
operations transactional. Unavailability is before the callback only;
failure after admission does not permit automatic fallback or replay.

The ordinary host test exercises a staged emulated register write, verifies
a single full-width hit, proves that publication remains inside the same
mapping/device borrow, and checks normal HVM CPU join, VM attachment,
detachment and teardown afterwards. CPU completion in this test is
modeled, not hardware.

## Remaining production prerequisite: sealed fetch

v4 only supplies address and direction evidence. This v5 borrow does not
stabilize instruction bytes fetched **before** the exit. Use an explicitly
owned executable span, sealed before entry and retained through retirement:
one immutable backing, no writable aliases or host updates, no DMA, and a
known immutable instruction translation. A narrow flat unpaged profile can
avoid proving guest page-table changes in a first production test. Verify
the captured mode and instruction bytes against that view under the HVCPU
execution gate. A live GVA callback, a readonly mapping by itself, or merely
holding this route lease is not sufficient.

Only then use a supported decoded operand to enter the static route scope.
Ordinary CPU quiescence, the code seal and the pinned aperture are three
different obligations. Use the established staged device completion
contract and test it independently on the eventual combined tree; this
candidate does not merge or override M2.
