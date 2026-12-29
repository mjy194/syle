#include "console.h"
#include <stddef.h>
#include <stdint.h>
#ifndef SYLE_KERNEL
#include <efilib.h>
#endif

/* Self-authored 5x7 bitmap glyphs. Lowercase is deliberately displayed as
 * uppercase. Unsupported/control bytes display '?' (except CR/LF/TAB).
 * No OS font services, heap allocations or firmware calls in output paths. */
static const uint8_t font[96][7] = {
    ['!'-32]={4,4,4,4,4,0,4}, ['"'-32]={10,10,10,0,0,0,0},
    ['#'-32]={10,31,10,10,31,10,0}, ['$'-32]={4,15,20,14,5,30,4},
    ['%'-32]={25,25,2,4,8,19,19}, ['&'-32]={12,18,20,8,21,18,13},
    ['\''-32]={4,4,8,0,0,0,0}, ['('-32]={2,4,8,8,8,4,2},
    [')'-32]={8,4,2,2,2,4,8}, ['*'-32]={0,21,14,31,14,21,0},
    ['+'-32]={0,4,4,31,4,4,0}, [','-32]={0,0,0,0,0,4,8},
    ['-'-32]={0,0,0,31,0,0,0}, ['.'-32]={0,0,0,0,0,0,4},
    ['/'-32]={1,2,2,4,8,8,16},
    ['0'-32]={14,17,19,21,25,17,14}, ['1'-32]={4,12,4,4,4,4,14},
    ['2'-32]={14,17,1,2,4,8,31}, ['3'-32]={30,1,1,14,1,1,30},
    ['4'-32]={2,6,10,18,31,2,2}, ['5'-32]={31,16,16,30,1,1,30},
    ['6'-32]={14,16,16,30,17,17,14}, ['7'-32]={31,1,2,4,8,8,8},
    ['8'-32]={14,17,17,14,17,17,14}, ['9'-32]={14,17,17,15,1,1,14},
    [':'-32]={0,4,0,0,4,0,0}, [';'-32]={0,4,0,0,4,4,8},
    ['<'-32]={1,2,4,8,4,2,1}, ['='-32]={0,0,31,0,31,0,0},
    ['>'-32]={16,8,4,2,4,8,16}, ['?'-32]={14,17,1,2,4,0,4},
    ['@'-32]={14,17,23,21,23,16,14},
    ['A'-32]={14,17,17,31,17,17,17}, ['B'-32]={30,17,17,30,17,17,30},
    ['C'-32]={14,17,16,16,16,17,14}, ['D'-32]={30,17,17,17,17,17,30},
    ['E'-32]={31,16,16,30,16,16,31}, ['F'-32]={31,16,16,30,16,16,16},
    ['G'-32]={14,17,16,23,17,17,15}, ['H'-32]={17,17,17,31,17,17,17},
    ['I'-32]={14,4,4,4,4,4,14}, ['J'-32]={7,2,2,2,2,18,12},
    ['K'-32]={17,18,20,24,20,18,17}, ['L'-32]={16,16,16,16,16,16,31},
    ['M'-32]={17,27,21,21,17,17,17}, ['N'-32]={17,25,21,19,17,17,17},
    ['O'-32]={14,17,17,17,17,17,14}, ['P'-32]={30,17,17,30,16,16,16},
    ['Q'-32]={14,17,17,17,21,18,13}, ['R'-32]={30,17,17,30,20,18,17},
    ['S'-32]={15,16,16,14,1,1,30}, ['T'-32]={31,4,4,4,4,4,4},
    ['U'-32]={17,17,17,17,17,17,14}, ['V'-32]={17,17,17,17,17,10,4},
    ['W'-32]={17,17,17,21,21,21,10}, ['X'-32]={17,17,10,4,10,17,17},
    ['Y'-32]={17,17,10,4,4,4,4}, ['Z'-32]={31,1,2,4,8,16,31},
    ['['-32]={14,8,8,8,8,8,14}, ['\\'-32]={16,8,8,4,2,2,1},
    [']'-32]={14,2,2,2,2,2,14}, ['^'-32]={4,10,17,0,0,0,0},
    ['_'-32]={0,0,0,0,0,0,31}, ['`'-32]={8,4,2,0,0,0,0},
    ['{'-32]={2,4,4,8,4,4,2}, ['|'-32]={4,4,4,4,4,4,4},
    ['}'-32]={8,4,4,2,4,4,8}, ['~'-32]={0,0,8,21,2,0,0}
};

enum { MAX_DIM = 8192 };
static struct syle_framebuffer boot_fb;
static struct {
    volatile uint32_t *pixels;
    uint32_t width, height, stride, columns, rows, x, y, foreground, background;
    uint32_t scale, cell_w, cell_h;
    int bgr;
} screen;

static uint32_t color(uint8_t r, uint8_t g, uint8_t b) {
    return screen.bgr ? ((uint32_t)r << 16) | ((uint32_t)g << 8) | b
                      : ((uint32_t)b << 16) | ((uint32_t)g << 8) | r;
}
static void clear(void) {
    for (uint32_t y = 0; y < screen.height; ++y)
        for (uint32_t x = 0; x < screen.width; ++x)
            screen.pixels[(uintptr_t)y * screen.stride + x] = screen.background;
    screen.x = screen.y = 0;
}
#ifdef SYLE_KERNEL
extern void krnl_diag_register_boot_fb(void (*putc_fn)(char), void (*panic_style_fn)(void),
                                       void (*rebind_base_fn)(void *));
#endif
void console_bind(const struct syle_framebuffer *fb) {
    screen.pixels = NULL;
    boot_fb.valid = 0;
#ifdef SYLE_KERNEL
    krnl_diag_register_boot_fb(console_putc, console_panic_style, console_rebind_base);
#endif
    if (!fb || fb->valid != 1 || fb->format > 1) return;
    uint32_t w = fb->width, h = fb->height, stride = fb->stride;
    uint32_t scale = (w >= 2048 && h >= 1440) ? 4 : 2;
    uint32_t cell_w = 6 * scale, cell_h = 8 * scale;
    if (w < cell_w || h < cell_h || w > MAX_DIM || h > MAX_DIM ||
        stride < w || stride > MAX_DIM) return;
    uint64_t needed = (uint64_t)stride * h * sizeof(uint32_t);
    uint64_t base = fb->base;
    if (!base || (base & 3) || needed > fb->size ||
        base > (uint64_t)(uintptr_t)-1 - needed) return;
    screen.width = w; screen.height = h; screen.stride = stride;
    screen.scale = scale; screen.cell_w = cell_w; screen.cell_h = cell_h;
    screen.columns = w / cell_w; screen.rows = h / cell_h;
    screen.bgr = fb->format == 1;
    screen.foreground = color(225, 240, 250);
    screen.background = color(8, 18, 30);
    screen.pixels = (volatile uint32_t *)(uintptr_t)base;
    boot_fb = *fb;
    clear();
}
void console_rebind_base(void *virt_base) {
    if (!screen.pixels || !virt_base) return;
    screen.pixels = (volatile uint32_t *)virt_base;
}
#ifdef SYLE_KERNEL
int syle_boot_console_bind(const struct syle_framebuffer *fb) {
    console_bind(fb);
    return console_available();
}
#endif
#ifndef SYLE_KERNEL
/* GOP can live on a child output handle. Resolve its nearest PCI parent
 * while Boot Services are still available. A console splitter may have none. */
static UINT32 gop_pci_owner(EFI_BOOT_SERVICES *bs, EFI_GRAPHICS_OUTPUT_PROTOCOL *selected) {
    EFI_GUID graphics = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
    EFI_GUID device_path = EFI_DEVICE_PATH_PROTOCOL_GUID;
    EFI_GUID pci_io = EFI_PCI_IO_PROTOCOL_GUID;
    EFI_HANDLE *handles = NULL;
    UINTN count = 0;
    UINT32 owner = 0;
    if (!bs->LocateHandleBuffer || !bs->HandleProtocol || !bs->LocateDevicePath || !bs->FreePool ||
        EFI_ERROR(uefi_call_wrapper(bs->LocateHandleBuffer, 5, ByProtocol, &graphics, NULL, &count, &handles)))
        return 0;
    for (UINTN i = 0; i < count; ++i) {
        EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
        EFI_DEVICE_PATH *path = NULL;
        EFI_HANDLE parent = handles[i];
        EFI_PCI_IO_PROTOCOL *pci = NULL;
        UINTN segment, bus, dev, fn;
        if (EFI_ERROR(uefi_call_wrapper(bs->HandleProtocol, 3, parent, &graphics, (void **)&gop)) ||
            gop != selected) continue;
        if (EFI_ERROR(uefi_call_wrapper(bs->HandleProtocol, 3, parent, &pci_io, (void **)&pci))) {
            if (EFI_ERROR(uefi_call_wrapper(bs->HandleProtocol, 3, parent, &device_path, (void **)&path)) ||
                !path || EFI_ERROR(uefi_call_wrapper(bs->LocateDevicePath, 3, &pci_io, &path, &parent)) ||
                EFI_ERROR(uefi_call_wrapper(bs->HandleProtocol, 3, parent, &pci_io, (void **)&pci))) continue;
        }
        if (pci && !EFI_ERROR(uefi_call_wrapper(pci->GetLocation, 5, pci, &segment, &bus, &dev, &fn)) &&
            segment < 65535 && bus < 256 && dev < 32 && fn < 8)
            owner = 1u + (UINT32)((segment << 16) | (bus << 8) | (dev << 3) | fn);
        break;
    }
    uefi_call_wrapper(bs->FreePool, 1, handles);
    return owner;
}
void console_init(EFI_BOOT_SERVICES *bs) {
    EFI_GUID guid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    console_bind(NULL);
    if (!bs || EFI_ERROR(uefi_call_wrapper(bs->LocateProtocol, 3, &guid, NULL, (void **)&gop))) return;
    if (!gop || !gop->Mode || !gop->Mode->Info ||
        gop->Mode->SizeOfInfo < sizeof(EFI_GRAPHICS_OUTPUT_MODE_INFORMATION)) return;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = gop->Mode->Info;
    if (info->PixelFormat != PixelRedGreenBlueReserved8BitPerColor &&
        info->PixelFormat != PixelBlueGreenRedReserved8BitPerColor) return;
    const struct syle_framebuffer fb = {
        .base = gop->Mode->FrameBufferBase, .size = gop->Mode->FrameBufferSize,
        .width = info->HorizontalResolution, .height = info->VerticalResolution,
        .stride = info->PixelsPerScanLine,
        .format = info->PixelFormat == PixelBlueGreenRedReserved8BitPerColor ? 1 : 0,
        .valid = 1, .pci_owner = gop_pci_owner(bs, gop)
    };
    /* Copy metadata. Output never dereferences GOP or invokes firmware. */
    console_bind(&fb);
}
#endif
void console_snapshot(struct syle_framebuffer *out) { *out = boot_fb; }
int console_available(void) { return screen.pixels != NULL; }
static void newline(void) {
    screen.x = 0;
    if (++screen.y < screen.rows) return;
    /* Never read back from VRAM (slow on real GPUs); wrap cleanly to top. */
    clear();
}
void console_putc(char c) {
    if (!screen.pixels) return;
    if (c == '\n') { newline(); return; }
    if (c == '\r') { screen.x = 0; return; }
    if (c == '\t') { for (unsigned i = 0; i < 4; ++i) console_putc(' '); return; }
    unsigned ch = (unsigned char)c;
    if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
    if (ch < 32 || ch > 126) ch = '?';
    if (screen.x == screen.columns) newline();
    for (unsigned y = 0; y < screen.cell_h; ++y)
        for (unsigned x = 0; x < screen.cell_w; ++x) {
            int ink = y < 7 * screen.scale && x < 5 * screen.scale &&
                      (font[ch - 32][y / screen.scale] & (1u << (4 - x / screen.scale)));
            uintptr_t offset = (uintptr_t)(screen.y * screen.cell_h + y) * screen.stride +
                               screen.x * screen.cell_w + x;
            screen.pixels[offset] = ink ? screen.foreground : screen.background;
        }
    ++screen.x;
}
void console_panic_style(void) {
    if (!screen.pixels) return;
    screen.foreground = color(255, 235, 225);
    screen.background = color(88, 8, 12);
    clear();
}
