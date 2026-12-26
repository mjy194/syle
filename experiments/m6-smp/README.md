# Interactive SMP seed

Run from the repository root on x86-64 Linux with a static C toolchain,
Linux KVM headers, Python 3 and e2fsprogs. Keep the launcher in the same
shell invocation if the environment gives each command a private `/tmp`.

```sh
seed=$(sh experiments/m6-smp/build-seed.sh) || exit 1
printf '%s\n' "$seed"
```

The default input is the local, untracked `efi/build/nest16-fixture/seed.img`
(SHA-256 `77b1adae61a250f687ad16425b8066b7d28f6a0d2e587c8e996e3826f839e68c`).
Its kernel supports up to 128 CPUs. To use a fresh fixture, build the
64 MiB disk with an EFI-stub SMP kernel, built-in KVM Intel and the M2
BusyBox ext2 root as described in [L1 SMP](../l1-smp/README.md).
Use the plain build without `--nested` and pass its disk as the first argument.

```sh
sh experiments/l1-smp/build-disk.sh "$bzimage" "$rootfs" "$efi_prefix" "$fixture"
seed=$(sh experiments/m6-smp/build-seed.sh "$fixture/seed.img") || exit 1
```

The builder copies the disk into a new private `/tmp/syle-m6-seed.*` directory,
replaces `/sbin/smp-init`, installs a freshly compiled M4 `/bin/l2-probe`,
verifies both files by readback and runs `e2fsck -fn` before writing partition
2 back into the copy. The pool gives B and C separate writable overlays.

For a direct boot check, use the following command with `-smp 1` and `-smp 4`.

```sh
qemu-system-x86_64 -accel tcg -cpu max -smp 4 -m 512 \
  -bios /usr/share/edk2/x64/OVMF.4m.fd \
  -drive "if=virtio,format=raw,snapshot=on,file=$seed" \
  -display none -serial stdio -monitor none -nic none -no-reboot
```

Expect `SYLE_DISK_ROOT_READY` and `SMP_ONLINE=0` or `SMP_ONLINE=0-3`.
Under TCG the probe reports `vmx=0` and `KVM_PROBE_DONE rc=1`. A successful
nested run requires `vmx=1`, `KVM_L2_64_RESUME_PASS` and `KVM_PROBE_DONE rc=0`.
Both paths enter a serial BusyBox shell. Run `/bin/l2-probe --long-mode` there
to repeat the probe. It exercises one L2 vCPU and does not test every L1 CPU.

## KVM acceptance

Use a host with nested VMX, enough distinct physical cores, matching GNU-EFI
and OVMF inputs, and a standalone Windows qcow2 for mixed runs. The launcher
builds in a temporary directory, starts M2 with disk snapshots, drives the
[serial manager](../../hvpp/docs/phase6-ui.md), and stops QEMU on exit.

```sh
inputs=$PWD/efi/build/win11-queue-recheck
run_pool() {
    python3 -B experiments/m6-smp/run-pool.py "$seed" "$inputs/deps/usr" \
        "$inputs/code.fd" "$inputs/vars.fd" --timeout 160 "$@"
}
run_pool --host-cpus 4 --vcpus 2,2,0
run_pool --host-cpus 2 --vcpus 2,2,0
run_pool --host-cpus 2 --vcpus 1,2,0 --nested
run_pool --host-cpus 2 --vcpus 2,1,1
run_pool --host-cpus 4 --vcpus 4,1,0 --windows "$disk"
run_pool --host-cpus 4 --vcpus 4,2,0 --windows "$disk"
run_pool --host-cpus 4 --vcpus 4,2,1 --windows "$disk" --nested
```

For the shared-core Nested regression, run the additional case below.

```sh
run_pool --host-cpus 2 --vcpus 1,1,1 --dual-nested
```

A and C both use CPU 0 in alternating batches. Both generations must pass
the long-mode L2 probe. After destroying either Nested guest, the surviving
guest runs the probe again before its peer is rebuilt. B runs alone while
both are paused. The local KVM run completed with two ordinary vCPU migrations
and returned to the initial `0x309` pages. The host lifetime test separately
holds 128 EPT02 trees on the same simulated core with identical EPTP12 values,
then checks exhaustion, failed page release and out-of-order reuse.

To capture desktop evidence, add `--observe-windows NEW_DIRECTORY` to a mixed
run. QMP saves four PNGs at roughly one-minute intervals after Linux boots.
Each capture is followed by a fresh command on B. Inspect the images manually.
They can contain personal information. The automated checks cover lifecycle,
Linux shell replies, private writes, online CPUs, the selected L2 probe,
dispatch counters and final page counts. They cannot establish Windows login,
guest CPU enumeration or responsiveness to keyboard and mouse input.

For manual builds use `m2/build.py` with `--vm-pool A,B,C --host-cpus N`
in place of `--vcpus`. Each slot must fit the host. The launcher accepts
2–4 host cores and reserves the full pool even with C disabled.

## Local evidence

All seven configurations above completed under QEMU/KVM. Linux-only runs
returned to the initial PMM count of `0x309` pages and mixed runs to `0x40e`.
The four-core `2,2,0` run recorded 10 vCPU migrations and no sharing. With
two cores the same pair shared CPUs across batches. `2,1,1` exercised both
parallel batches and sharing. In `4,2,1` the first C ran the long-mode L2
probe and the replacement C booted with VMX hidden. The extended VMX profile
is scoped to A after an earlier C probe returned `KVM_EXIT_FAIL_ENTRY`.

In the additional `4,2,0` observation, Windows 11 displayed its desktop and
taskbar and Linux B answered all four commands. Both guests were subsequently
replaced and drained. An earlier observation reported `M6 execution failed`
after three samples. The cause remains undetermined. This run establishes
desktop rendering and concurrent shell progress for the observed interval.
It does not establish long-term stability or bare-metal operation.

The host contract suite includes 6,240 scheduling cases and fault injection
for worker retirement, migration and resource release. Hardware VMX faults,
physical PCI passthrough, VT-d and AMD SVM were not tested on bare metal.
