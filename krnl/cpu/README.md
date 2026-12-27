# Physical CPU and SMP primitives

This directory owns physical CPU identity/topology, AP startup, local APIC,
CPU-local interrupt state, and SMP coordination. It does not own task scheduling
or HV/vCPU policy.

The C++20 service uses the [AP bootstrap ABI](../../include/krnl/smp_cpu.h)
and the assembly trampoline in this directory. The C bootstrap fixture and
legacy diagnostics share that ABI. AP capacity comes from `HOST_AP_LIMIT`.

The [N18/N19 probe](../tests/smp_probe.cpp) exercises the kernel service.
The [legacy diagnostics](../../experiments/smp/) own their ACPI parser,
VMX, EPT, shootdown and Nested experiments. Keep those dependencies out
of the physical CPU service.

## Kernel AP workers

Single-CPU hosts run locally on the BSP and skip AP startup. When APs are
needed, the BSP chooses one startup path for the group. Use
`prepare_aps` for a custom entry, or
`prepare_workers` for kernel callbacks. Both use the same one-shot trampoline
and `start_ap` sequence. The BSP initializes its local APIC before startup.

Each kernel worker has one mailbox. The BSP serializes `call`, `park` and `wait`,
but different APs may have outstanding work concurrently. A callback runs on
the AP stack with interrupts disabled. In IPI mode vector 0x40 acknowledges
the interrupt before returning to the worker. Poll mode uses `pause`.

`call` and `park` wait for at most the given number of pause iterations after
submission. `pending` keeps the request live. Keep its callback and context
valid and use `wait` on that AP until completion or terminal fault. `busy`
rejects a second submission even if the previous result is still uncollected.
`send_failed` means the BSP cancelled the request before the AP claimed it.
`parked` is terminal and retains the AP stack, tables and trampoline. A fault
does not imply rollback of callback side effects.

Host Glue uses polling workers. `worker_call` reserves a target before the
submitter fills resident arguments. The BSP or a peer AP submits the task,
then joins it and copies the result before releasing the slot. The AP never
reads the ticket. A kick on vector 0x40 only acknowledges the interrupt.

If join times out, the AP still executes the callback. It publishes the
nonzero token after the last argument access, then frees the slot. Collect
that token exactly once with `collect_retired`. Each AP retains up to 128
receipts. A duplicate or exhausted receipt set rejects new tokened calls.
Tokenless resident cleanup remains available. Close admission before using
`drain_worker` to establish quiescence. An offline or faulted AP fails drain.

Polling groups may register one BSP callback at startup. An online AP sends
one 64-bit value with `request_bsp`. Only a BSP in `worker_call::join` can
claim it. The callback must finish without waiting on workers or acquiring
locks held by the caller. Expiry before claim withdraws the request. Expiry
after claim leaves the value in the mailbox until the handler returns. Either
case reports failure. Host Glue uses this path only for local BSP INVEPT.
