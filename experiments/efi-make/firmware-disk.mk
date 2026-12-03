# After firmware-console.mk, before firmware-ovmf-quiet.mk.
FQ_KERNEL := build/krnl-firmware-disk.elf
FQ_OBSERVER := build/fdisk-observer.o
build/fdisk-observer.o: KFLAGS += -DSYLE_FIRMWARE_CODE_ROM -DSYLE_FIRMWARE_PAUSE -DSYLE_FIRMWARE_HALT -DSYLE_FIRMWARE_CONSOLE -DSYLE_FIRMWARE_DISK
build/fdisk-observer.o: ../hv/experiments/quiet/firmware_disk_observe.inc ../hv/experiments/quiet/firmware_console_observe.inc ../hv/firmware_halt_observe.inc
build/fdisk-%.o: ../krnl/virtio_blk/%.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/fdisk-main.o: ../krnl/main.c | build
	$(CC) $(KFLAGS) -DSYLE_FIRMWARE_PROBE -DSYLE_FIRMWARE_DISK -c $< -o $@
build/fdisk-loader.o: src/main.c | build
	$(CC) $(CFLAGS) -DSYLE_FIRMWARE_DISK -c $< -o $@
build/fdisk-loader.so: build/fdisk-loader.o $(BOOT_OBJS)
	$(LD) $(LDFLAGS) $(EFI_LIB)/crt0-efi-x86_64.o $^ -L$(EFI_LIB) -lefi -lgnuefi -o $@
build/firmware-disk-BOOTX64.EFI: build/fdisk-loader.so
	$(OBJCOPY) $(SECTIONS) -O efi-app-x86_64 $< $@
FP_OBJS := $(filter-out build/fp-main.o,$(FP_OBJS)) build/fdisk-main.o
build/krnl-firmware-disk.elf: build/fdisk-backend.o build/fdisk-transport.o build/fdisk-firmware_ram_adapter.o build/fconsole-model.o build/fconsole-uart.o build/fhalt-model.o build/fpause-model.o build/fq-firmware_code_rom.o
.PHONY: firmware-disk
firmware-disk: build/krnl-firmware-disk.elf build/firmware-disk-BOOTX64.EFI

build/fdisk-lvt-mask.o: ../hv/firmware_irq_lvt.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/krnl-firmware-disk.elf: build/fdisk-lvt-mask.o

build/fdisk-linux-gs.o: ../hvpp/vm/vcpu/gs_msr.cpp | build
	$(CXX) $(filter-out -std=c11,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -I../krnl -c $< -o $@
build/fdisk-linux-msr.o: ../hvpp/vm/vcpu/gs_msr_stage.cpp | build
	$(CXX) $(filter-out -std=c11,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -I../krnl -c $< -o $@
build/krnl-firmware-disk.elf: build/fdisk-linux-gs.o build/fdisk-linux-msr.o

FQ_LINK_EXCLUDE := build/fp-firmware_cpu_mode.o build/fi-de-firmware_mmio_memory.o build/fq-firmware_active_cpu_tsc.o
build/fdisk-cpu.o: ../hv/firmware_boot_cpu.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/fdisk-mode.o: ../hv/firmware_cpu_mode.c | build
	$(CC) $(KFLAGS) -DSYLE_FIRMWARE_BOOT_LINUX -I../krnl -c $< -o $@
build/fdisk-memory.o: ../hv/firmware_mmio_memory.c | build
	$(CC) $(KFLAGS) -DSYLE_FIRMWARE_BOOT_LINUX -I../krnl -c $< -o $@
build/krnl-firmware-disk.elf: build/fdisk-cpu.o build/fdisk-mode.o build/fdisk-memory.o

build/fdisk-active-tsc.o: ../hv/firmware_active_cpu_tsc.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/krnl-firmware-disk.elf: build/fdisk-active-tsc.o

build/fdisk-microcode.o: ../hv/linux_microcode_model.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/fdisk-cpu-commit.o: ../hv/linux_cpu_commit.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/fdisk-linux-policy.o: ../hv/linux_vcpu_policy.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/fdisk-msr-bank.o: ../hvpp/vm/vcpu/msr_bank.cpp | build
	$(CXX) $(filter-out -std=c11,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -I../krnl -c $< -o $@
build/krnl-firmware-disk.elf: build/fdisk-microcode.o build/fdisk-cpu-commit.o build/fdisk-linux-policy.o build/fdisk-msr-bank.o

# Preserve loader bounds; debugging sections are not guest runtime bytes.
FQ_POST_LINK = $(OBJCOPY) --only-keep-debug $@ $@.debug && $(OBJCOPY) --strip-debug

build/fdisk-invlpg.o: ../hv/firmware_boot_invlpg.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/krnl-firmware-disk.elf: build/fdisk-invlpg.o

build/fdisk-pit2.o: ../hv/devices/pit/channel2.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/krnl-firmware-disk.elf: build/fdisk-pit2.o

build/fdisk-sysenter.o: ../hvpp/vm/vcpu/sysenter_msr.cpp | build
	$(CXX) $(filter-out -std=c11,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -I../krnl -c $< -o $@
build/krnl-firmware-disk.elf: build/fdisk-sysenter.o

build/fdisk-debug.o: ../hvpp/vm/vcpu/debug.cpp | build
	$(CXX) $(filter-out -std=c11,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -I../krnl -c $< -o $@
build/krnl-firmware-disk.elf: build/fdisk-debug.o

FDISK_LEGACY := linux_port80 linux_pic04_domain linux_pic04_runtime pic_master_04 pic_master_04_glue pit0 linux_uart_runtime linux_uart_model_io guest_wait
build/fdisk-legacy-%.o: ../krnl/%.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/fdisk-legacy-%.o: ../hv/%.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/krnl-firmware-disk.elf: $(addprefix build/fdisk-legacy-,$(addsuffix .o,$(FDISK_LEGACY)))

build/fdisk-gp.o: ../hv/runtime/firmware_gp_policy.c | build
	$(CC) $(KFLAGS) -DSYLE_FIRMWARE_BOOT_LINUX -I../krnl -c $< -o $@
build/fdisk-gp-event.o: ../hvpp/vm/vcpu/gp_event.cpp | build
	$(CXX) $(filter-out -std=c11,$(KFLAGS)) -std=c++20 -fno-exceptions -fno-rtti -c $< -o $@
build/krnl-firmware-disk.elf: build/fdisk-gp.o build/fdisk-gp-event.o
