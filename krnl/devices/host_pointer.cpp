#include "../../include/syle/host_pointer.h"

extern "C" {
#include "virtio_blk/xhci_bot.h"
}

extern "C" bool host_pointer_present(void) {
    return syle_xhci_mouse_present();
}

extern "C" bool host_pointer_read(host_pointer_sample *out) {
    uint8_t report[3]{};
    if (!out || !syle_xhci_mouse_read(report))
        return false;
    *out = {static_cast<uint8_t>(report[0] & 7u), static_cast<int8_t>(report[1]), static_cast<int8_t>(report[2])};
    return true;
}
