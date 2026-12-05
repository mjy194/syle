# After firmware-disk.mk. Explicit native PIO backing + guest IRQ5.
build/fdisk-observer.o: KFLAGS += -DSYLE_FIRMWARE_PERSISTENT
build/fdisk-observer.o: ../hv/experiments/quiet/firmware_persistent_observe.inc
build/fdisk-rw-backend.o: ../hv/devices/virtio_blk/rw_backend.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/fdisk-rw-transport.o: ../hv/devices/virtio_blk/rw_transport.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/fdisk-ata.o: ../krnl/virtio_blk/ata_pio.c | build
	$(CC) $(KFLAGS) -DSYLE_PERSISTENT_KVM_FIXTURE -I../krnl -c $< -o $@
build/fdisk-xhci.o: ../krnl/virtio_blk/xhci_bot.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/fdisk-vtd.o: ../krnl/vtd_iommu.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/fdisk-pci-pt.o: ../hv/pci_passthrough.c ../hvpp/vm/devices/pci_pt_mapping.h ../hvpp/pci_pt_policy.h ../hvpp/hv/pci_pt_hw.h | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/fdisk-pci-pt-mapping.o: ../hvpp/vm/devices/pci_pt_mapping.cpp ../hvpp/vm/devices/pci_pt_mapping.hpp ../hvpp/vm/devices/pci_pt_mapping.h | build
	$(CXX) $(filter-out -std=%,$(KFLAGS)) -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only -c $< -o $@
build/fdisk-pci-pt-policy.o: ../hvpp/pci_pt_policy.cpp ../hvpp/pci_pt_policy.hpp ../hvpp/pci_pt_policy.h | build
	$(CXX) $(filter-out -std=%,$(KFLAGS)) -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only -c $< -o $@
build/fdisk-pci-pt-hw.o: ../hvpp/hv/pci_pt_hw.cpp ../hvpp/hv/pci_pt_hw.hpp ../hvpp/hv/pci_pt_hw.h | build
	$(CXX) $(filter-out -std=%,$(KFLAGS)) -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only -c $< -o $@
build/fdisk-legacy-pic_master_04.o: KFLAGS += -DSYLE_PIC_IRQ5
build/krnl-firmware-disk.elf: build/fdisk-rw-backend.o build/fdisk-rw-transport.o build/fdisk-ata.o build/fdisk-xhci.o build/fdisk-vtd.o build/fdisk-pci-pt.o build/fdisk-pci-pt-mapping.o build/fdisk-pci-pt-policy.o build/fdisk-pci-pt-hw.o

build/fdisk-host-block.o: ../krnl/host_block.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/krnl-firmware-disk.elf: build/fdisk-host-block.o

build/fdisk-host-pointer.o: ../krnl/host_pointer.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/krnl-firmware-disk.elf: build/fdisk-host-pointer.o

build/fdisk-host-i8042.o: ../krnl/host_i8042.c | build
	$(CC) $(KFLAGS) -I../krnl -c $< -o $@
build/krnl-firmware-disk.elf: build/fdisk-host-i8042.o
