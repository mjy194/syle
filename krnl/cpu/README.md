# Physical CPU and SMP primitives

This directory owns physical CPU identity/topology, AP startup, local APIC,
CPU-local interrupt state, and SMP coordination. It does not own task scheduling
or HV/vCPU policy.

## Kernel AP workers

With `SYLE_HOST_SMP`, the BSP chooses one startup path for the group. Use
`prepare_aps` for a custom entry (including the existing HV workers), or
`prepare_workers` for kernel callbacks. Both use the same one-shot trampoline
and `start_ap` sequence. The BSP initializes its local APIC before startup.

Each kernel worker has one mailbox. The BSP serializes submissions and waits,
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
