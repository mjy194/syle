# Include AFTER firmware-ovmf-irq.mk; only observer output scheduling differs.
FQ_KERNEL ?= build/krnl-ovmf-quiet.elf
FQ_OBSERVER ?= build/fq-firmware_ovmf_quiet_observe.o
FQ_HOST_POOL := $(FQ_OBSERVER:.o=-host-pool.o)
# Project the same storage options for the C observer and C++ pool.
FQ_REFERENCE = $(if $(filter -DSYLE_RUNTIME_SMP% -DSYLE_NESTED_VMX_TIMER% -DSYLE_WINDOWS_GUEST%,$(KFLAGS)),-DSYLE_FAST_REFERENCE)
$(FQ_OBSERVER): ../hv/runtime/firmware_runtime.cpp $(FQ_HOST_POOL) | build
	$(CXX) $(filter-out -std=%,$(KFLAGS)) $(FQ_REFERENCE) -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only -I../krnl -DSYLE_FIRMWARE_PROBE -DLRTC_FIRMWARE_COLD_BOOT -DSYLE_CACHE_KVM_FIXTURE -DSYLE_FIRMWARE_IRQ_FIXTURE -DSYLE_FPM_SCI_CONTROL -c $< -o $@
$(FQ_HOST_POOL): ../hvpp/hv/host_pool.cpp ../hvpp/hv/host_pool.hpp ../hvpp/hv/host_pool.h ../hv/core/firmware_host_pool.h ../hv/core/firmware_cpu.h | build
	$(CXX) $(filter-out -std=%,$(KFLAGS)) $(FQ_REFERENCE) -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only -c $< -o $@
build/fq-firmware_observer_compact.o: ../krnl/firmware_observer_compact.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
$(FQ_KERNEL): $(filter-out build/k-exceptions-asm.o,$(KCOMMON)) $(KRUNTIME) $(filter-out build/fp-firmware_probe.o build/fp-rom.o,$(FP_OBJS)) $(filter-out build/fc-firmware_ovmf_clock_observe.o build/fc-firmware_clock_apic_transaction.o build/fc-firmware_mmio_memory.o build/fc-firmware_fwcfg.o build/fc-firmware_pci_probe.o build/fc-firmware_piix_pm.o build/fc-firmware_pmtimer.o,$(FC_OBJS)) $(FQ_OBSERVER) $(FQ_HOST_POOL) build/fq-firmware_piix_pm_sci.o build/fq-firmware_pmtimer_sci.o build/fk-firmware_cache_kvm_native.o build/fk-firmware_wbinvd.o build/fk-firmware_tpm_absent.o build/fk-firmware_tpm_transaction.o build/fk-firmware_vars_rom.o build/fk-firmware_dirty_transaction.o build/fk-firmware_dirty_cas.o build/fk-firmware_vars_dirty.o build/fk-firmware_vars_dirty_transaction.o build/fk-firmware_accessed_cas.o build/fk-firmware_apic_accessed.o build/fk-firmware_apic_accessed_transaction.o build/fk-firmware_apic_svr_dirty.o build/fk-firmware_apic_svr_dirty_transaction.o build/fk-firmware_timer_div2to1.o build/fk-firmware_clock_apic_transaction.o build/fo-rom.o $(IRQ_OBJS) build/fq-firmware_observer_compact.o build/fq-firmware_irq_lvt_same.o build/fq-firmware_cmos_index_read.o build/fq-firmware_cmos_rate_same.o build/fq-firmware_cmos_valid_write.o build/fq-firmware_cmos_alarm_read.o build/fq-firmware_fwcfg_bootmenu.o build/fq-firmware_tsc_read.o build/fq-firmware_active_cpu_tsc.o build/fq-firmware_observer_stack.o build/fq-firmware_pci_enum.o build/fi-de-firmware_mmio_memory.o ../krnl/link.ld
	$(LD) $(KERNEL_LINK_FLAGS) -nostdlib -static -T ../krnl/link.ld $(filter-out $(FQ_LINK_EXCLUDE),$(filter %.o,$^)) -o $@
	$(if $(FQ_POST_LINK),$(FQ_POST_LINK) $@)
.PHONY: firmware-ovmf-quiet
firmware-ovmf-quiet: $(FQ_KERNEL)

build/fq-firmware_irq_lvt_same.o: ../hvpp/vm/irq/firmware_irq_lvt.cpp | build
	$(CXX) $(KCXXFLAGS) -I../krnl -c $< -o $@

build/fq-firmware_cmos_index_read.o: ../hvpp/vm/devices/firmware_cmos_access.cpp | build
	$(CXX) $(filter-out -std=%,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -I../krnl -c $< -o $@

build/fq-firmware_cmos_rate_same.o: ../hvpp/vm/devices/firmware_cmos_access.cpp | build
	$(CXX) $(filter-out -std=%,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -I../krnl -c $< -o $@

build/fq-firmware_cmos_valid_write.o: ../hvpp/vm/devices/firmware_cmos_access.cpp | build
	$(CXX) $(filter-out -std=%,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -I../krnl -c $< -o $@

build/fq-firmware_cmos_alarm_read.o: ../hvpp/vm/devices/firmware_cmos_access.cpp | build
	$(CXX) $(filter-out -std=%,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -I../krnl -c $< -o $@

# Explicit absence of fw_cfg kernel blobs; default firmware model unchanged.
build/fq-firmware_fwcfg_bootmenu.o: ../hvpp/vm/devices/firmware_fwcfg.cpp | build
	$(CXX) $(filter-out -std=%,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -I../krnl -DFFC_NO_KERNEL_BLOBS -DFFC_BOOT_MENU_DEFAULT -c $< -o $@

build/fq-firmware_tsc_read.o: ../hv/firmware_tsc_read.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/fq-firmware_active_cpu_tsc.o: ../hvpp/vm/vcpu/firmware_active_cpu_tsc.cpp | build
	$(CXX) $(KCXXFLAGS) -I../krnl -c $< -o $@

build/fq-firmware_observer_stack.o: ../hv/firmware_observer_stack.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@

# Synthetic host bridge complete readonly256B view; observation profile only.
build/fq-firmware_pci_enum.o: ../hvpp/vm/devices/firmware_pci_probe.cpp | build
	$(CXX) $(KCXXFLAGS) -I../krnl -DFPI_HOSTBRIDGE_READONLY_CONFIG -DFPI_HOSTBRIDGE_ENUM_NO_RESOURCES -c $< -o $@

build/fq-firmware_piix_pm_sci.o: ../hvpp/vm/devices/firmware_piix_pm.cpp | build
	$(CXX) $(filter-out -std=%,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -I../krnl -DSYLE_FPM_SCI_CONTROL -c $< -o $@
build/fq-firmware_pmtimer_sci.o: ../hvpp/vm/devices/firmware_pmtimer.cpp | build
	$(CXX) $(KCXXFLAGS) -I../krnl -DSYLE_FPM_SCI_CONTROL -c $< -o $@
