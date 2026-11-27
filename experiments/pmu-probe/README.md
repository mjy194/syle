# x86-64 guest PMU probe

Build the EFI application with the same GNU EFI prefix used for the M2 firmware.

```sh
sh guest/uefi-disk/build.sh "$out" "$prefix" experiments/pmu-probe/boot.c
python3 guest/uefi-disk/make-disk.py --efi "$out/BOOTX64.EFI" --output "$out/probe.img"
```

Boot the resulting disposable disk on the BSP. The EFI console prints CPUID
leaf 0x0a, the result of reading IA32_PERF_GLOBAL_CTRL, and the result of
writing the value read (zero if the read faulted). The probe installs a
temporary #GP handler around the MSR tests and restores the firmware IDT and
interrupt flags before printing the results. A `*_gp` value of 1 means the
access raised #GP. Interpret `value` only when the read succeeded.

The VMX line reports the VM-entry and VM-exit capability
MSRs selected using IA32_VMX_BASIC bit 55. In their upper 32 bits, entry bit
13 and exit bit 12 indicate that loading IA32_PERF_GLOBAL_CTRL is allowed.
When leaf 0x0a advertises instructions retired and the global control MSR is
accessible, the BSP also programs idle PMC0, runs a 2,000-iteration loop,
disables the counter, and reads it twice. PASS requires at least 4,000
retired instructions and identical frozen readings. This EFI probe runs in L1.
The standalone PMU transaction tests run with `sh krnl/tests/firmware_boot_cpu.sh`.
