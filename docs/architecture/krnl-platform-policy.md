# Kernel platform policy for early block storage and VT-d

Firmware makes the selection; neither USB/ATA transport nor VT-d makes a
decision based on the hypervisor brand. The production defaults claim no
early-storage controller and do not offer a VT-d assignment backend.

## Early storage

Choose `SYLE_BLOCK_DEVICE=ata|xhci`, `SYLE_BLOCK_VIEW=whole|gpt`,
`SYLE_BLOCK_BDF` (segment-0 bus:8/device:5/function:3 as an integer), and
`SYLE_BLOCK_SECTORS` (expected capacity, in 512-byte sectors). The ATA
path is still restricted to the fixed supported PIIX device at `0x28`,
the expected fixture serial, an IDENTIFY-confirmed 512-byte logical sector,
and a whole-disk view. For xHCI also set
`SYLE_BLOCK_ROOT_PORT` (one-based). No different controller, root port,
or backing span is tried if the selected target cannot be opened.

A GPT view requires `SYLE_BLOCK_FIRST` and `SYLE_BLOCK_COUNT` for one
exact partition, plus the expected disk GUID, `SYLE_BLOCK_GPT_LO` and
`SYLE_BLOCK_GPT_HI` (on-disk bytes 0–7 and 8–15 interpreted as little-endian
64-bit words, written as hex). It validates the primary header and entries
and rejects overlapping or ambiguous matches. Whole-disk mode is explicit,
not a fallback. Persistent xHCI whole-disk selection also requires the
expected GPT disk GUID to verify disk identity.

`SYLE_BLOCK_PERSIST` is **off** unless explicitly enabled. The selected
store then uses a sparse, private RAM overlay (up to 4,096 dirty 4 KiB
pages; allocation failure or a full overlay rejects a new dirty page).
Reads see completed writes, a flush commits no physical media, and close
discards the RAM copy. Persistent mode preserves transport write/flush
semantics for the selected view only. The selected BOT backing no longer
gets an implicit log extent. The independent EFI loader boot-log output
predates this storage-binding policy, stays unchanged, and is not covered
by its no-writeback guarantee. Serial diagnostics remain.
The default Guest frontend still uses the existing loader-supplied readonly
disk image rather than attaching early storage to Guest virtio-blk.

## VT-d

`SYLE_IOMMU_BDF` explicitly allows one segment-0, bus-0, function-0 PCI
function (the scope of existing discovery); default `0x10000` allows none.
The host-storage BDF cannot be selected for assignment. Existing device
classification, RMRR exclusion, DMA range validation, quiesce/retry and
assignment checks still apply. The kernel also requires an actual matching
DMAR DRHD, a present PCI function, and VT-d MMIO registers advertising
usable translation, passthrough for unassigned devices, and an in-page
IOTLB register. The first register mutation requires the unit to still be
idle. This does not disable active unowned translation, interrupt remapping,
or queued invalidation. Cleanup acts only on locally issued translation
and root-pointer operations and retains their pages until it can finish.
A nested platform is considered under the same conditions; a configured
BDF alone is never evidence of usable virtual IOMMU hardware.
