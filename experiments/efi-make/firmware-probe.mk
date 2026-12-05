# Additive supervisor-only reset/mode-switch probe; no default dependency.
FP_MODS = firmware_probe_mem firmware_layout firmware_memory firmware_vcpu_plan firmware_vcpu_host firmware_cpu_mode firmware_probe linux_vcpu_prepare linux_vcpu_host vmx_host linux_vcpu_backend linux_vcpu_state linux_vcpu_native
FP_OBJS = build/fp-hvcpu.o  build/fp-ept.o build/fp-page_resources.o $(addprefix build/fp-,$(addsuffix .o,$(FP_MODS))) build/fp-main.o build/fp-exceptions-asm.o build/fp-native-asm.o build/fp-rom.o
build/fp-%.o: ../krnl/%.c | build
	$(CC) $(KFLAGS) -I../krnl -DSYLE_FIRMWARE_PROBE -c $< -o $@
build/fp-%.o: ../hv/%.c | build
	$(CC) $(KFLAGS) -I../krnl -DSYLE_FIRMWARE_PROBE -c $< -o $@
build/fp-main.o: ../krnl/main.cpp | build
	$(CXX) $(KCXXFLAGS) -DSYLE_FIRMWARE_PROBE -c $< -o $@
build/fp-exceptions-asm.o: ../hvpp/hv/native/host_fault.S firmware-probe.mk | build
	$(CC) -g -fno-pie -DLINUX_GUEST_PROBE $(EXCEPTION_ASM_FLAGS) -c $< -o $@
build/fp-native-asm.o: ../hvpp/hv/vmx/cpu_entry.S | build
	$(CC) -g -fno-pie $(FP_NATIVE_FLAGS) -c $< -o $@
build/fp-rom/reset.bin: ../guest/firmware-probe/reset.S ../guest/firmware-probe/link.ld ../guest/firmware-probe/build.sh | build
	sh ../guest/firmware-probe/build.sh "$(abspath build/fp-rom)"
build/fp-rom.S: build/fp-rom/reset.bin
	printf '%s\n' '.section .rodata,"a",@progbits' '.balign 16' '.global firmware_probe_start,firmware_probe_end' 'firmware_probe_start:' '.incbin "$(abspath build/fp-rom/reset.bin)"' 'firmware_probe_end:' '.section .note.GNU-stack,"",@progbits' > $@
build/fp-rom.o: build/fp-rom.S
	$(CC) -g -fno-pie -c $< -o $@
build/krnl-firmware-probe.elf: $(filter-out build/k-exceptions-asm.o,$(KCOMMON)) $(KRUNTIME) $(FP_OBJS) ../krnl/link.ld
	$(LD) -nostdlib -static -T ../krnl/link.ld $(filter %.o,$^) -o $@
.PHONY: firmware-probe
firmware-probe: build/krnl-firmware-probe.elf

# Shared VMX machinery, independent of the Guest loader.
build/fp-vmx_host.o: ../hvpp/hv/vmx/vmx_session.cpp | build
	$(CXX) $(filter-out -std=c11,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -I../krnl -DSYLE_FIRMWARE_PROBE -c $< -o $@
build/fp-linux_vcpu_host.o: ../hvpp/boot/linux.cpp | build
	$(CXX) $(filter-out -std=c11,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -I../krnl -DSYLE_FIRMWARE_PROBE -c $< -o $@
build/fp-linux_vcpu_backend.o: ../hvpp/hv/vmx/vmx_native.cpp | build
	$(CXX) $(filter-out -std=c11,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -I../krnl -DSYLE_FIRMWARE_PROBE -c $< -o $@
build/fp-firmware_vcpu_host.o: ../hvpp/mach/firmware.cpp | build
	$(CXX) $(filter-out -std=c11,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -I../krnl -DSYLE_FIRMWARE_PROBE -c $< -o $@

build/fp-page_resources.o: ../hvpp/hv/page_resources.cpp | build
	$(CXX) $(filter-out -std=c11,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -c $< -o $@

build/fp-ept.o: ../hvpp/hv/vmx/ept.cpp | build
	$(CXX) $(filter-out -std=c11,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -c $< -o $@

build/fp-linux_vcpu_native.o: ../hvpp/hv/vmx/cpu_native.cpp | build
	$(CXX) $(filter-out -std=c11,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -DSYLE_FIRMWARE_PROBE -c $< -o $@

build/fp-linux_vcpu_state.o: ../hvpp/vm/vcpu/state.cpp | build
	$(CXX) $(filter-out -std=c11,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -DSYLE_FIRMWARE_PROBE -c $< -o $@

build/fp-hvcpu.o: ../hvpp/hv/hvcpu.cpp | build
	$(CXX) $(filter-out -std=c11,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -DSYLE_FIRMWARE_PROBE -c $< -o $@
