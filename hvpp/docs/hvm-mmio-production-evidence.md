# MMIO production dependency: normalized VMX address evidence

> Historical candidate. See the [current VM design](vm-design.md) for the production exit path.

This candidate is an increment on HVM v2
`8929528a8ae87936fb256b6624867b80fed6e9ed`. It does not include the
v3 host pilot. Ordinary VMX capture now exposes `hv_exit::translated_data()`;
the old exits, including legacy MMIO and nested reflection, have the same
dispatch as before. SVM has no new producer. The normalized sample adds
no hardware reads, no width, no new device route and no completion ticket.

The sample is one observed access, not a whole decoded instruction. The
VMX backend requires a genuine ordinary EPT-violation exit, valid translated
linear/physical address fields, exactly one data direction and no event
delivery in progress. It conservatively omits the sample for unrecognized
qualifiers or EPT permission bits. Optional linear-address attributes are
ignored; their values provide no proof. The field does **not** assert that
the GPA names a device, that the access starts at that address, or that
subsequent bytes are in the same region. See [the Intel SDM EPT qualification table](https://cdrdv2-public.intel.com/812396/326019-sdm-vol-3c.pdf#page=102).
New normalized consumers should not inspect vendor qualifications.

## Can an existing single-vCPU static route opt in today?

No. The separation can be done inside the existing HVCPU, VM memory and
VM bus boundaries, but the current contracts do not supply two leases:

1. **An execution view.** The VMX running guard and VM step/stop guard
   cover CPU execution and drain, not immutable code bytes. Today's
   `guest_mem_sink` delegates live GVA reads to `krnl_guest_gva_read`;
   `guest_gva_to_gpa` walks current tables. `vmem::add` checks guest-address
   intersections but does not assert exclusive sealed backing for executable
   bytes. A readonly GPA mapping is not a reclaim, alias or DMA guarantee.
2. **A route view.** `vmem` can represent a trapped region and the bus can
   register a fixed device aperture. Nothing in that pair proves a single
   stable full-width owner until CPU and device completion end. For
   example, legacy `bus::mmio` can select a claim before explicit ranges,
   and its registration and unregister APIs do not borrow a route for an
   outstanding instruction. A stop request is not a completed stop.

## Smallest safe production slice

- Start with an explicit one-vCPU, no-DMA/no-passthrough profile and a fixed
  trapped aperture. Give the CPU a read-only execution view of
  **sealed backing and its translation** for the duration of the run and
  pending result. Use flat unpaged mode first if the launcher can prove
  it, not an approximation for pageable Guests. Hold that view until
  completion and prevent incompatible map changes and backing release.
- Under that view, decode only a narrow ordinary MOV and require its
  direction and first linear byte to match the normalized sample. Verify
  a single contiguous translated page covers the complete operand and
  have the upper VM pin a single explicit covering bus entry and trapped
  region of the same Guest. In this strict path, do not route through the
  legacy implicit fallbacks.
- Keep the proof, pin and same-HVCPU ticket until instruction and device
  publication have both retired. Use the staged device completion
  contract where required. Do not overlay or replace M2 behavior with
  the standalone v2 adapter. Decline unsupported cases before any device
  effect, with no implicit replay or fallback inside an attempted
  transaction. No separate HV I/O container is needed.

The host test exercises the real VMX output construction using scripted
register-exit transport for ordinary read/write samples, and checks that
a separate ordinary HLT does not reuse the previous sample. This validates
producer plumbing only. It does not certify runtime hardware semantics,
a stable instruction view, bus ownership or a production MMIO read/write.
