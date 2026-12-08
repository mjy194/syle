#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
candidate=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
cd "${RECOVERY_SOURCE:-$candidate}"
tmp=$(mktemp -d /tmp/syle-lpa-test.XXXXXX)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
EFI_INC=${EFI_INC:-/usr/include/efi}
api=${SESSION_API_DIR:-hv}
# SESSION_API_DIR points to krnl/ in the verified session API archive when the
# manager-owned headers are not yet integrated. Never substitute guessed types.
test -r "$api/linux_guest_session.h"
test -r "$api/linux_guest_manager.h"
devices=${DEVICE_API_DIR:-hv}
apic=${GUEST_APIC_API_DIR:-hv}
decoder=${MMIO_DECODER_DIR:-hv}
decoder_src=hvpp/vm/vmem/guest_mmio_mov.cpp
if [ -n "${MMIO_DECODER_DIR:-}" ]; then decoder_src="$decoder/guest_mmio_mov.c"; fi
sources="$candidate/hv/linux_profile_service.c"
sources="$sources "'hv/linux_profile_prepare.c hv/linux_profile_activation.c hv/linux_profile_gate.c hv/linux_cpu_profile.c hv/linux_acpi_reduced_install.c hv/linux_acpi_reduced.c hv/linux_acpi_topology.c hv/linux_ioapic_mmio.c hv/linux_apic_dispatch.c hv/linux_apic_mmio.c hv/linux_apic_msr.c hv/linux_mmio_memory.c hv/linux_guest_irq_glue.c hv/linux_guest_irq_adapter.c hv/linux_irq_glue.c hvpp/vm/external_irq.cpp hv/linux_irq_adapter.c hv/linux_nonpresent_pf.c hv/linux_disabled_apic.c hv/linux_invlpg.c hvpp/vm/vcpu/msr.cpp hv/linux_debug_disabled.c hvpp/vm/devices/pic/masked.cpp hvpp/vm/devices/pio_adapters.cpp hv/linux_pause.c hvpp/vm/devices/rtc.cpp hvpp/vm/devices/pit/channel2.cpp  hvpp/vm/devices/pit/channel0.cpp hv/pic0.c hv/pic0_ports.c hv/pic0_glue.c hv/pit0_transaction.c hvpp/vm/guest_wait.cpp hv/legacy_irq_runtime.c hvpp/vm/devices/linux_port80.cpp hv/linux_feature_control.c hv/linux_misc_features.c hv/linux_msr_gp.c hv/linux_idle_pit.c hv/linux_i8042_absent.c hvpp/vm/devices/pic/master.cpp hvpp/vm/devices/pic/pic_master_04_glue.cpp hvpp/vm/devices/legacy_isa.cpp  hvpp/vm/devices/pic/pic04_runtime.cpp hv/linux_pic04_idle.c hv/linux_int3.c hv/linux_guest_dispatch.c hv/linux_user_pf.c hv/linux_guest_snapshot.c hvpp/vm/vcpu/microcode_model.cpp hvpp/vm/vcpu/cpu_commit.cpp hvpp/vm/vcpu/policy.cpp hv/linux_vcpu_cr.c   hv/linux_efer_commit.c  hvpp/vm/vcpu/state.cpp hvpp/hv/hvcpu.cpp hv/linux_pf_guard_v5.c hv/linux_vcpu_event.c hv/linux_high_pf.c hv/linux_high_pf_data.c hv/linux_pt_diag.c hv/linux_pt_permissions.c hvpp/vm/devices/uart/runtime.cpp   hvpp/vm/devices/uart/model.cpp'
apic_model=hvpp/vm/vcpu
apic_ext=cpp
if [ -n "${GUEST_APIC_API_DIR:-}" ]; then
    apic_model=$apic
    if [ ! -f "$apic_model/lapic.cpp" ]; then apic_ext=c; fi
fi
python3 "$syle_test_root/tools/host_cc.py" -include "$candidate/hv/linux_vcpu_host.h" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -I"$apic" -I"$decoder" -I"$devices" -I"$candidate/krnl" -Ikrnl -Ihv -I"$api" -Ikrnl/host-tests "$candidate/krnl/tests/linux_profile_service.c" $sources "$apic_model/guest_apic.$apic_ext" "$apic_model/lapic.$apic_ext" "$apic_model/lapic_timer.$apic_ext" "$decoder_src" "${DEVICE_API_DIR:-hvpp/vm/devices}/ioapic.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
for src in hvpp/vm/devices/pit/channel0.cpp hv/pic0.c hv/pic0_ports.c hv/pic0_glue.c hv/pit0_transaction.c hvpp/vm/guest_wait.cpp hv/legacy_irq_runtime.c hvpp/vm/devices/linux_port80.cpp hv/linux_feature_control.c hv/linux_misc_features.c hv/linux_msr_gp.c hv/linux_idle_pit.c hv/linux_i8042_absent.c hvpp/vm/devices/pic/master.cpp hvpp/vm/devices/pic/pic_master_04_glue.cpp hvpp/vm/devices/legacy_isa.cpp hvpp/vm/devices/pio_adapters.cpp hvpp/vm/devices/pic/pic04_runtime.cpp hv/linux_pic04_idle.c hv/linux_int3.c hv/linux_guest_dispatch.c hv/linux_user_pf.c hv/linux_profile_activation.c hv/linux_profile_gate.c; do
 case "$src" in
 *.cpp)
 ${CXX:-c++} -include "$candidate/hv/linux_vcpu_host.h" -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -I"$apic" -I"$decoder" -I"$devices" -I"$candidate/krnl" -Ikrnl -Ihv -I"$api" -Ikrnl/host-tests -c "$src" -o "$tmp/$(basename "$src").o" ;;
 *)
 python3 "$syle_test_root/tools/host_cc.py" -include "$candidate/hv/linux_vcpu_host.h" -std=c11 -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -I"$apic" -I"$decoder" -I"$devices" -I"$candidate/krnl" -Ikrnl -Ihv -I"$api" -Ikrnl/host-tests -c "$src" -o "$tmp/$(basename "$src").o" ;;
 esac
done

python3 "$syle_test_root/tools/host_cc.py" -include "$candidate/hv/linux_vcpu_host.h" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -I"$candidate/krnl" -Ikrnl -Ihv -I"$api" "$candidate/hv/linux_guest_session.c" "$candidate/krnl/tests/linux_guest_session.c" -o "$tmp/session"
ASAN_OPTIONS=detect_leaks=0 "$tmp/session"
for f in linux_profile_service linux_guest_session linux_guest_manager linux_guest_startup; do
 python3 "$syle_test_root/tools/host_cc.py" -include "$candidate/hv/linux_vcpu_host.h" -std=c11 -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -I"${EFI_INC:?set EFI include directory}" -I"$EFI_INC/x86_64" -DMG_FIXED_INPUTS_VERIFIED -DMG_EXPERIMENTAL_APIC -include "$candidate/krnl/ring3.h" -I"$candidate/krnl" -I"$apic" -I"$decoder" -I"$devices" -Ikrnl -Ihv -I"$api" -c "$candidate/hv/$f.c" -o "$tmp/$f.o"
done
