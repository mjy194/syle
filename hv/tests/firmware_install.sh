#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
for config in default windows runtime; do
    flags=''
    case "$config" in
      windows) flags='-DSYLE_WINDOWS_GUEST -DSYLE_GUEST_SMP -DSYLE_GUEST_VCPU_COUNT=4 -DSYLE_HOST_PARALLEL -DSYLE_NESTED_VMX';;
      runtime) flags='-DSYLE_RUNTIME_SMP -DSYLE_GUEST_SMP -DSYLE_GUEST_VCPU_COUNT=4 -DSYLE_HOST_PARALLEL -DSYLE_NESTED_VMX';;
    esac
    python3 "$here/../../tools/host_cc.py" -std=c11 -DSYLE_TEST_UMACH_MOCK_MACHINE_BRIDGE -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -fsanitize=undefined \
        -fno-sanitize-recover=undefined $flags -I"$build" -DSYLE_TEST_UMACH_MOCK_VMM "$here/firmware_install.c" "$here/uefi_machine_control_stub.c" "$here/uefi_host_mp_stub.cpp" "$here/../../hvpp/mach/umach.cpp" -o "$build/test"
    "$build/test"
    python3 "$here/../../tools/host_cc.py" -std=c11 -DSYLE_TEST_UMACH_MOCK_MACHINE_BRIDGE -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -fsanitize=undefined \
        -fno-sanitize-recover=undefined $flags -I"$build" \
        "$here/firmware_registration.cpp" "$here/uefi_machine_control_stub.c" "$here/uefi_host_mp_stub.cpp" "$here/../../hvpp/mach/umach.cpp" \
        "$here/../../hvpp/vm/guest_control.cpp" "$here/../../hvpp/hv/hv.cpp" "$here/../../hvpp/hv/hvmem.cpp" "$here/../../hvpp/hv/vmx/ept.cpp" "$here/../../hvpp/hv/vmx/vmx_backend.cpp" "$here/../../hvpp/hv/vmx/vmx_session.cpp" \
        "$here/../../hvpp/vm/vm.cpp" "$here/../../hvpp/vm/vclock.cpp" "$here/../../hvpp/vm/scheduler.cpp" "$here/../../hvpp/vm/exit_dispatch.cpp" "$here/../../hvpp/vmm.cpp" "$here/../../hvpp/vmm_cpu.cpp" "$here/../../hvpp/vm/vcpu/state.cpp" "$here/../../hvpp/hv/hvcpu.cpp" \
                "$here/../../hvpp/vm/devices/vdev.cpp" "$here/../../hvpp/vm/devices/ioapic.cpp" "$here/../../hvpp/vm/devices/pci_serial.cpp" "$here/../../hvpp/vm/devices/firmware_fwcfg.cpp" "$here/../../hvpp/vm/devices/acpi_tables.cpp" "$here/../../hvpp/vm/devices/virtio_blk/backend.cpp" "$here/../../hvpp/vm/devices/virtio_blk/transport.cpp" "$here/../../hvpp/vm/devices/virtio_blk/rw_backend.cpp" "$here/../../hvpp/vm/devices/virtio_blk/rw_transport.cpp" \
        "$here/../../hvpp/vm/devices/pio_adapters.cpp" \
        "$here/../../hvpp/vm/devices/hpet.cpp" \
        "$here/../../hvpp/vm/devices/pit/channel2.cpp" \
        "$here/../../hvpp/vm/devices/pit/channel0.cpp" \
        "$here/../../hvpp/vm/devices/pic/masked.cpp" \
        "$here/../../hvpp/vm/devices/pic/master.cpp" \
        "$here/../../hvpp/vm/devices/uart/model.cpp" \
        "$here/../../hvpp/vm/devices/uart/runtime.cpp" \
        "$here/../../hvpp/vm/devices/legacy_isa.cpp" -o "$build/registration"
    "$build/registration"
done
