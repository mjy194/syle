# Kernel boot and user image staging

This directory owns kernel entry/runtime, boot metadata consumption, firmware
probe setup, Ring-3 transition and ELF loading. The EFI/boot protocol types are
defined by public headers under `include/syle/`.
