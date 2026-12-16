# HVM guest-physical memory breakpoints (opt-in)

The HV provides a per-HVM GPA range and reports a typed data-access hit from
the vCPU that saw it. This is an explicit C++ interface for a VM/VMM, not a
new MMIO emulator or a host hardware debug register.

## Configuration and event

1. A C++ controller must call `vm::bind_memory_for_breakpoints(domain, machine)`
   before creating any HVM vCPU, then publish its ordinary Stage-2 map.
   Normal `bind_memory` and the firmware/Mach VMM attachment remain disabled;
   their controllers do not consume these events. No live opt-in switch.
2. Call `hvm::set_memory_breakpoint(gpa, size, id)`. The GPA and size must be
   4 KiB aligned, nonempty and within the managed 48-bit GPA layout. One
   range is at most 64 pages, and up to 16 non-overlapping ranges can be
   configured. The entire range must currently have **no** Stage-2 leaf;
   directly mapped RAM/ROM and partial overlaps are rejected. Separate HVMs
   may register the same GPA.
3. Call the ordinary `hvcpu::run()` or upper `vm::step_cpu()`. For a hit the
   reason is `exit_reason::memory_breakpoint` and `hv_exit.memory_breakpoint`
   contains the HVM-local ID, observed GPA, and read/write direction. The
   upper step returns `exit_act::memory_breakpoint` without calling devices.
   On a concurrent range change, the upper step returns `exit_act::retry`
   before polling timers, dequeuing an interrupt or entering the Guest;
   raw `hvcpu::run` returns `busy`. Yield and reschedule after the range edit
   completes. Neither path loops or treats this contention as a Guest fault.
   There is no operand width, instruction advancement, completion ticket or
   automatic restart. This is the GPA observed by hardware, not necessarily
   the start of an operand or the first action of a multi-access instruction.
4. After observing a hit, the owner decides when to run the vCPU again.
   Retrying with the range still unmapped can hit again. To grant ordinary
   access, call `clear_memory_breakpoint(id)`, then install the intended
   mapping and publish it using the existing VM memory API. Clearing removes
   only the declaration; it never maps a page or retires an instruction.

## Scope and synchronization

- Phase 1 is ordinary Intel VMX final data reads/writes on unmapped GPA
  apertures, using the existing EPT-denial path. No execution breakpoints,
  runtime RAM watch overlays, byte-granular/per-direction permissions,
  transparent resume, nested virtualization, SVM claims or device DMA
  interception. If any range is armed, an EPT violation with no valid GPA is
  rejected rather than guessed to be outside the ranges. A violation in a
  known watched range must also have the existing final-data read/write
  evidence. Neither rejection invokes the legacy MMIO dispatcher.
- All managed vCPUs in the HVM share its range set. Configuration and
  revocation return `busy` while a member is in a vCPU step (including
  exit handling) or the shared map is being edited. Published hits describe the
  configuration at exit; clearing does not erase a delivered event.
- The owning VM may record a trapped region for the range but cannot install
  a backing mapping that overlaps a live breakpoint. Ordinary non-overlapping
  mapping, legacy PIO/strings/MMIO and device assignment remain unchanged.
  The MMU owner already controls Stage-2 permission changes and invalidation.
  Detaching a closed mapping view clears its breakpoint declarations.

Ordinary scripted host verification:
`sh hv/tests/hvm_scalar_io.sh memory-breakpoints`. It runs only the
breakpoint fixture. The fixture uses normal shared Stage-2 mapping APIs and
models vCPU exits, not native VT-x, SVM, nesting or DMA.
