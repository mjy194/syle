# xHCI device ownership

The current `virtio_blk/xhci_bot.c` combines five owners. The migration keeps
the C ABI at `host_block` and `host_pointer`, then moves the implementation
behind these internal C++ types:

| Type | Owns | Does not own |
| --- | --- | --- |
| `xhci::controller` | PCI BAR mapping, capability/operational/runtime registers, doorbells, command/event rings, controller state | Disk policy, USB class policy, PMM implementation |
| `xhci::dma_page` / `xhci::dma_pool` | `krnl::mem::page` backing for DCBAA, rings, contexts, reports and batch buffers | Guest RAM and page-table policy |
| `xhci::usb_bus` | Slot, endpoint and interface enumeration, control transfers | BOT read/write policy |
| `xhci::bot_transport` | BOT CBW/data/CSW transactions, residual validation, suspended transfer state | PCI discovery and block selection |
| `xhci::block_device` | Explicit policy binding, sector capacity, read/write/flush adapter and close state | Guest vCPU lifecycle |
| `xhci::pointer_device` | HID mouse report ring and nonblocking sample consumption | Keyboard and guest input policy |

## Ownership rules

* `controller` owns the MMIO `krnl::page::mapping` until `close()` succeeds.
* Every DMA allocation stores a `krnl::mem::page`; a physical address without
  its page owner is not a valid live resource.
* `usb_bus` and `bot_transport` borrow a live controller and cannot outlive it.
* `block_device` and `pointer_device` are independent adapters. A storage
  close does not tear down the mouse interface.
* A suspended BOT task remains owned by `bot_transport`; `service()` either
  completes it or retains it for retry.
* Failure is terminal for the affected object. `close()` retains ownership if
  hardware teardown or DMA release fails.

## Migration boundary

The existing C entry points in `xhci_bot.h` remain compatibility adapters while
the implementation is split. No new public `include/krnl` interface is added
by this design. The first implementation step should move register and DMA
helpers behind `controller` and `dma_pool`; BOT and block policy follow after
those resources have explicit owners.
