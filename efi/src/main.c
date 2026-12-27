#include <efi.h>
#include <efilib.h>
#include "console.h"
#include "menu.h"
#include "../../include/syle/boot.h"
#include "../../include/syle/boot_platform.h"
#include "../../include/syle/boot_loader.h"

/* Stage 0 is a loader/debug harness, not yet a VMX hypervisor. */
static inline void out8(UINT16 port, UINT8 value) {
    __asm__ volatile ("outb %0,%1" : : "a"(value), "Nd"(port));
}
static inline UINT8 in8(UINT16 port) {
    UINT8 value;
    __asm__ volatile ("inb %1,%0" : "=a"(value) : "Nd"(port));
    return value;
}
static int uart_present;
static void serial_init(void) {
    /* QEMU COM1 prototype: absent legacy UART is allowed. No physical probing claim. */
    if (in8(0x3fd) == 0xff) return;
    out8(0x3ff, 0x5a);
    if (in8(0x3ff) != 0x5a) return;
    uart_present = 1;
    out8(0x3f9, 0); out8(0x3fb, 0x80);
    out8(0x3f8, 1); out8(0x3f9, 0);
    out8(0x3fb, 3); out8(0x3fa, 0xc7); out8(0x3fc, 0x0b);
}
static void serial_putc(char c) {
    if (!uart_present) return;
    /* Bound polling so an absent UART cannot hang the loader. */
    for (UINTN i = 0; i < 10000; ++i) {
        if (in8(0x3fd) & 0x20) { out8(0x3f8, (UINT8)c); return; }
    }
    /* Stop retrying a wedged transmitter on every subsequent character. */
    uart_present = 0;
}
static void log_char(char c) {
    /* Commit serial output before touching a potentially broken framebuffer. */
    if (c == '\n') serial_putc('\r');
    serial_putc(c);
    console_putc(c);
}
void log_text(const char *s) { while (*s) log_char(*s++); }
void log_hex(UINT64 value) {
    const char *digits = "0123456789abcdef";
    log_text("0x");
    for (int shift = 60; shift >= 0; shift -= 4)
        log_char(digits[(value >> shift) & 15]);
    log_text("\n");
}
static void log_cpu(void) {
    UINT32 a = 1, b, c, d;
    __asm__ volatile ("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    log_text(c & (1u << 5) ? "CPU.VMX=1 (capability only)\n" : "CPU.VMX=0\n");
    log_text(c & (1u << 31) ? "CPU.HYPERVISOR=1\n" : "CPU.HYPERVISOR=0\n");
    log_text("VMX.NOT_ATTEMPTED\n");
}

static struct syle_boot_info boot;
/* Keep the existing GDB breakpoint symbol; immediately enter the kernel. */
__attribute__((noinline, noreturn)) void stage0_post_ebs(void) {
    void (*entry)(const struct syle_boot_info *) = (void *)(UINTN)boot.kernel_entry;
    entry(&boot);
    for (;;) __asm__ volatile("cli; hlt");
}

enum final_stage { FINAL_NONE, FINAL_MAP, FINAL_ALLOCATE, FINAL_EXIT };
struct efi_context {
    EFI_HANDLE image;
    EFI_SYSTEM_TABLE *system;
    /* Only transaction adapters update these; cleanup must not erase cause. */
    enum final_stage final_stage;
    EFI_STATUS final_status;
    EFI_STATUS kernel_status;
    uint64_t kernel_requested_base;
    size_t kernel_requested_size;
};
static struct efi_context platform_context;

/* Files are read only while Boot Services are live, from this image's device.
 * Never retain protocol pointers in boot_info. All sizes are bounded. */
static int read_stream(void *context, void *buffer, size_t *bytes) {
    EFI_FILE_HANDLE file = context;
    return EFI_ERROR(uefi_call_wrapper(file->Read, 3, file, bytes, buffer));
}
static EFI_STATUS read_file(struct efi_context *ctx, CHAR16 *path,
                            void *buffer, UINTN capacity, UINTN *used) {
    EFI_LOADED_IMAGE *loaded = NULL;
    EFI_FILE_IO_INTERFACE *fs = NULL;
    EFI_FILE_HANDLE root = NULL, file = NULL;
    EFI_GUID image_guid = LOADED_IMAGE_PROTOCOL;
    EFI_GUID fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
    EFI_BOOT_SERVICES *bs = ctx->system->BootServices;
    EFI_STATUS status = uefi_call_wrapper(bs->HandleProtocol, 3, ctx->image,
                                         &image_guid, (void **)&loaded);
    if (EFI_ERROR(status)) return status;
    status = uefi_call_wrapper(bs->HandleProtocol, 3, loaded->DeviceHandle,
                              &fs_guid, (void **)&fs);
    if (EFI_ERROR(status)) return status;
    status = uefi_call_wrapper(fs->OpenVolume, 2, fs, &root);
    if (EFI_ERROR(status)) return status;
    status = uefi_call_wrapper(root->Open, 5, root, &file, path, EFI_FILE_MODE_READ, 0);
    if (!EFI_ERROR(status)) {
        status = syle_read_bounded(file, read_stream, buffer, capacity, used)
                 ? EFI_BAD_BUFFER_SIZE : EFI_SUCCESS;
        uefi_call_wrapper(file->Close, 1, file);
    }
    uefi_call_wrapper(root->Close, 1, root);
    return status;
}
#ifdef SYLE_UEFI_RUNTIME_PROFILE
static bool load_runtime_profile(struct efi_context *ctx) {
    struct syle_runtime_profile profile = {
        SYLE_DEFAULT_C ? 3u : SYLE_DEFAULT_B ? 2u : 1u,
        {SYLE_DEFAULT_A, SYLE_DEFAULT_B, SYLE_DEFAULT_C},
        boot.host_cpus ? boot.host_cpus : SYLE_DEFAULT_HOSTS, SYLE_DEFAULT_MENU
    };
    /* An explicit launch profile supersedes both boot.cfg and image defaults.
     * Only a missing file is optional. Never silently downgrade a bad record. */
    char data[32];
    UINTN used = 0;
    EFI_STATUS status = read_file(ctx, L"\\syle\\runtime.cfg", data, sizeof(data), &used);
    if (status != EFI_NOT_FOUND &&
        (EFI_ERROR(status) || !syle_runtime_profile_parse(data, used, &profile))) return false;
    if (!syle_runtime_profile_admitted(&profile)) return false;
    boot.runtime = profile;
    boot.host_cpus = (uint16_t)profile.hosts;
    return true;
}
#endif

static void platform_log(void *context, const char *text) {
    (void)context;
    log_text(text);
}
/* Update only the first sector of the preallocated SYLELOG1 file. The
 * loader owns the filesystem until the final memory-map transaction. */
#if defined(SYLE_UEFI_RUNTIME_PROFILE) && defined(SYLE_FIRMWARE_DISK)
static EFI_FILE_HANDLE early_file;
static char early_payload[496];
static UINT32 early_used,early_sequence;

static void early_stage(const char *stage) {
    if (!early_file) return;
    UINTN n = 0;
    while (stage[n]) ++n;
    if (n + 1 > sizeof early_payload - early_used) return;
    __builtin_memcpy(early_payload + early_used, stage, n);
    early_used += n;
    early_payload[early_used++] = '\n';
    struct { char magic[8]; UINT32 length, sequence; char payload[496]; }
        record = {{0}, early_used, ++early_sequence, {0}};
    __builtin_memcpy(record.magic, "SYLELOG1", sizeof record.magic);
    __builtin_memcpy(record.payload, early_payload, early_used);
    UINTN bytes = sizeof record;
    EFI_STATUS status = uefi_call_wrapper(early_file->SetPosition, 2, early_file, 0);
    if (!EFI_ERROR(status))
        status = uefi_call_wrapper(early_file->Write, 3, early_file, &bytes, &record);
    if (!EFI_ERROR(status) && bytes == sizeof record)
        status = uefi_call_wrapper(early_file->Flush, 1, early_file);
    if (EFI_ERROR(status) || bytes != sizeof record) log_text("EFI.EARLY_LOG_WRITE_FAILED\n");
}
/* The partition GUID keeps a failed boot attached to its originating disk.
 * Keep the variable until the filesystem has acknowledged the recovered log. */
static void recover_crash_log(EFI_SYSTEM_TABLE *system,EFI_HANDLE device,EFI_FILE_HANDLE root) {
    EFI_DEVICE_PATH *node = NULL;
    EFI_GUID dp = DEVICE_PATH_PROTOCOL;
    if (EFI_ERROR(uefi_call_wrapper(system->BootServices->HandleProtocol,3,device,&dp,(void **)&node))) return;
    for (;node && !IsDevicePathEnd(node);node=NextDevicePathNode(node)) {
        if (DevicePathNodeLength(node)<(int)sizeof(EFI_DEVICE_PATH)) return;
        if (DevicePathType(node)!=MEDIA_DEVICE_PATH || node->SubType!=MEDIA_HARDDRIVE_DP ||
            DevicePathNodeLength(node)<42) continue;
        HARDDRIVE_DEVICE_PATH *hd=(void *)node;
        if (hd->SignatureType!=SIGNATURE_TYPE_GUID) return;
        EFI_GUID guid;
        __builtin_memcpy(&guid,hd->Signature,16);
        __builtin_memcpy(boot.crash_esp_guid,&guid,16);
        EFI_RUNTIME_SERVICES *rt=system->RuntimeServices;
        if (!rt || !rt->SetVariable || !rt->GetVariable) return;
        boot.crash_set_variable=(UINTN)rt->SetVariable;
        UINT8 data[2048];
        UINTN size=sizeof(data);
        EFI_STATUS st=uefi_call_wrapper(rt->GetVariable,5,L"SyleLastFailure",&guid,NULL,&size,data);
        if (EFI_ERROR(st) || size!=sizeof(data) || __builtin_memcmp(data,"SYLELOG1",8)) return;
        UINT32 length;
        __builtin_memcpy(&length,data+8,sizeof(length));
        if (length>sizeof(data)-16) return;
        EFI_FILE_HANDLE file=NULL;
        st=uefi_call_wrapper(root->Open,5,root,&file,L"\\syle\\boot-failed.log",
                             EFI_FILE_MODE_CREATE|EFI_FILE_MODE_WRITE|EFI_FILE_MODE_READ,0);
        if (EFI_ERROR(st)) return;
        st=uefi_call_wrapper(file->Write,3,file,&size,data);
        if (!EFI_ERROR(st) && size==sizeof(data)) st=uefi_call_wrapper(file->Flush,1,file);
        EFI_STATUS closed=uefi_call_wrapper(file->Close,1,file);
        if (!EFI_ERROR(st) && !EFI_ERROR(closed) && size==sizeof(data))
            uefi_call_wrapper(rt->SetVariable,5,L"SyleLastFailure",&guid,0,0,NULL);
        return;
    }
}
static void early_open(EFI_HANDLE image, EFI_SYSTEM_TABLE *system) {
    EFI_BOOT_SERVICES *bs = system->BootServices;
    EFI_LOADED_IMAGE *loaded = NULL;
    EFI_FILE_IO_INTERFACE *fs = NULL;
    EFI_FILE_HANDLE root = NULL;
    EFI_GUID ig = LOADED_IMAGE_PROTOCOL, fg = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
    if (EFI_ERROR(uefi_call_wrapper(bs->HandleProtocol,3,image,&ig,(void **)&loaded)) ||
        EFI_ERROR(uefi_call_wrapper(bs->HandleProtocol,3,loaded->DeviceHandle,&fg,(void **)&fs)) ||
        EFI_ERROR(uefi_call_wrapper(fs->OpenVolume,2,fs,&root))) return;
    recover_crash_log(system,loaded->DeviceHandle,root);
    EFI_STATUS st = uefi_call_wrapper(root->Open,5,root,&early_file,L"\\syle\\boot.log",
                                     EFI_FILE_MODE_READ|EFI_FILE_MODE_WRITE,0);
    uefi_call_wrapper(root->Close,1,root);
    if (EFI_ERROR(st)) early_file = NULL;
    if (!early_file) { log_text("EFI.EARLY_LOG_UNAVAILABLE\n"); return; }
    UINT32 lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    UINT64 ticks = ((UINT64)hi << 32) | lo;
    char entry[] = "EFI.ENTRY session_tsc=0x0000000000000000";
    for (unsigned i = 0; i < 16; ++i) {
        entry[sizeof entry - 2 - i] = "0123456789abcdef"[ticks & 15];
        ticks >>= 4;
    }
    early_stage(entry);
}
static void early_close(void) {
    if (early_file) uefi_call_wrapper(early_file->Close,1,early_file);
    early_file = NULL;
}
#else
#define early_stage(stage) ((void)0)
#define early_open(image,system) ((void)0)
#define early_close() ((void)0)
#endif
static int platform_config(void *context, char *buffer, size_t capacity, size_t *used) {
    UINTN bytes = 0;
    EFI_STATUS status = read_file(context, L"\\syle\\boot.cfg", buffer, capacity, &bytes);
    *used = bytes;
    return status == EFI_NOT_FOUND ? 1 : EFI_ERROR(status) ? -1 : 0;
}
static int platform_key(void *context) {
    struct efi_context *ctx = context;
    EFI_INPUT_KEY key;
    if (!ctx->system->ConIn) return -1;
    EFI_STATUS status = uefi_call_wrapper(ctx->system->ConIn->ReadKeyStroke, 2,
                                         ctx->system->ConIn, &key);
    if (status == EFI_NOT_READY) return 0;
    if (EFI_ERROR(status)) return -1;
    return key.UnicodeChar <= 127 ? key.UnicodeChar : 0;
}
static void platform_stall(void *context, unsigned milliseconds) {
    struct efi_context *ctx = context;
    uefi_call_wrapper(ctx->system->BootServices->Stall, 1, (UINTN)milliseconds * 1000);
}
static int final_map(void *context, void *map, size_t *bytes, size_t *key,
                     size_t *stride, uint32_t *version) {
    struct efi_context *ctx = context;
    EFI_STATUS status = uefi_call_wrapper(ctx->system->BootServices->GetMemoryMap,
                                         5, bytes, map, key, stride, version);
    ctx->final_stage = FINAL_MAP;
    ctx->final_status = status;
    return status == EFI_BUFFER_TOO_SMALL ? SYLE_FW_SMALL :
           EFI_ERROR(status) ? SYLE_FW_ERROR : SYLE_FW_OK;
}
static int final_allocate(void *context, size_t bytes, void **map) {
    struct efi_context *ctx = context;
    EFI_STATUS status = uefi_call_wrapper(ctx->system->BootServices->AllocatePool,
                                          3, EfiLoaderData, bytes, map);
    ctx->final_stage = FINAL_ALLOCATE;
    ctx->final_status = status;
    return EFI_ERROR(status);
}
static void final_release(void *context, void *map) {
    struct efi_context *ctx = context;
    uefi_call_wrapper(ctx->system->BootServices->FreePool, 1, map);
}
static int final_exit(void *context, size_t key) {
    struct efi_context *ctx = context;
    EFI_STATUS status = uefi_call_wrapper(ctx->system->BootServices->ExitBootServices,
                                         2, ctx->image, key);
    ctx->final_stage = FINAL_EXIT;
    ctx->final_status = status;
    return status == EFI_INVALID_PARAMETER ? SYLE_FW_STALE :
           EFI_ERROR(status) ? SYLE_FW_ERROR : SYLE_FW_OK;
}
static int kernel_reserve(void *context, uint64_t *address, size_t size, void **destination) {
    struct efi_context *ctx = context;
    ctx->kernel_requested_base = *address;
    ctx->kernel_requested_size = size;
    EFI_STATUS status = uefi_call_wrapper(ctx->system->BootServices->AllocatePages,
                         4, AllocateAddress, EfiLoaderCode, size / 4096, address);
    ctx->kernel_status = status;
    *destination = EFI_ERROR(status) ? NULL : (void *)(UINTN)*address;
    return EFI_ERROR(status);
}
static void kernel_release(void *context, uint64_t address, size_t size) {
    struct efi_context *ctx = context;
    uefi_call_wrapper(ctx->system->BootServices->FreePages, 2, address, size / 4096);
}
/* Log once at the call site, never inside a map/EBS adapter. */
static void kernel_failure(const struct efi_context *ctx, int prepared) {
    if (prepared == -1) {
        log_text("ERROR.KERNEL_ELF\n");
        return;
    }
    log_text(prepared == -2 ? "ERROR.KERNEL_ADDRESS_UNAVAILABLE\n" : "ERROR.KERNEL_LOAD\n");
    if (prepared == -2) {
        log_text("KERNEL.ALLOCATE_PAGES status="); log_hex(ctx->kernel_status);
        log_text("KERNEL.REQUESTED_BASE="); log_hex(ctx->kernel_requested_base);
        log_text("KERNEL.REQUESTED_SIZE="); log_hex(ctx->kernel_requested_size);
    }
}
static void final_failure(const struct efi_context *ctx, const struct syle_exit_result *r) {
    log_text(r->attempted ? "ERROR.EXIT_BOOT_SERVICES\n" : "ERROR.FINAL_MEMORY_MAP\n");
    log_text("FINAL.STAGE=");
    log_text(ctx->final_stage == FINAL_MAP ? "GetMemoryMap\n" :
             ctx->final_stage == FINAL_ALLOCATE ? "AllocatePool\n" :
             ctx->final_stage == FINAL_EXIT ? "ExitBootServices\n" : "none\n");
    /* SMALL asks the helper to grow; rejection of that request is policy,
     * not a new firmware error. SUCCESS with invalid output is validation. */
    log_text("FINAL.CAUSE=");
    log_text(!EFI_ERROR(ctx->final_status) ||
             (ctx->final_stage == FINAL_MAP && ctx->final_status == EFI_BUFFER_TOO_SMALL)
             ? "transaction-rejected\n" : "firmware-error\n");
    log_text("FINAL.EFI_STATUS="); log_hex(ctx->final_status);
    log_text("FINAL.TRANSACTION_STATUS="); log_hex(r->status);
}
/* Config paths are validated printable ASCII, absolute on the boot volume. */
static void efi_path(CHAR16 *out, const char *path) {
    while (*path) {
        *out++ = *path == '/' ? L'\\' : (CHAR16)*path;
        ++path;
    }
    *out = 0;
}
static int platform_launch(void *context, const struct syle_boot_config *config) {
    struct efi_context *ctx = context;
    EFI_BOOT_SERVICES *bs = ctx->system->BootServices;
    EFI_STATUS status;
    const struct syle_boot_entry *entry = &config->entries[config->selected];
    CHAR16 path[SYLE_BOOT_PATH_LIMIT + 1];
    early_stage("EFI.LAUNCH_SELECTED");
    boot.mode = config->mode;
    boot.host_cpus = config->host_cpus;
    boot.restart_host = config->restart_host;
#ifdef SYLE_UEFI_RUNTIME_PROFILE
    if (boot.mode == SYLE_BOOT_NORMAL && !load_runtime_profile(ctx)) {
        log_text("ERROR.RUNTIME_PROFILE\n");
        return -1;
    }
#endif
#if defined(SMOKE_TEST) || defined(FAULT_TEST) || defined(RING3_TEST)
    log_text("BOOT.TEST_IMAGE_OVERRIDE (compiled diagnostic takes precedence)\n");
#endif
#if defined(SIMPLE_GUEST_PROTOTYPE) || (!defined(SMOKE_TEST) && !defined(FAULT_TEST) && !defined(RING3_TEST))
#ifdef SIMPLE_GUEST_PROTOTYPE
    /* Private transport for this opt-in prototype: V4 payload bytes carry the
     * external guest ELF instead of the management ELF. Default ABI is unchanged. */
    boot.mode = SYLE_BOOT_DIAGNOSTIC;
    {
        const UINTN maximum = SYLE_BOOT_SIMPLE_GUEST_MAX_BYTES;
#else
    if (boot.mode == SYLE_BOOT_NORMAL) {
        #ifdef SYLE_FIRMWARE_DISK
        const UINTN maximum = 64u * 1024u * 1024u;
#else
        const UINTN maximum = 64 * 1024;
#endif
#endif
        void *program = NULL;
        status = uefi_call_wrapper(bs->AllocatePool, 3, EfiLoaderData, maximum, &program);
        if (EFI_ERROR(status)) { log_text("ERROR.USER_IMAGE_ALLOC\n"); return -1; }
        UINTN size = 0;
        const char *payload = entry->payload;
        if (!payload[0]) {
#ifdef SIMPLE_GUEST_PROTOTYPE
            payload = "/syle/guest.elf";
#elif defined(SYLE_FIRMWARE_DISK)
            payload = "/syle/disk.img";
#else
            payload = "/syle/mgmt.elf";
#endif
        }
        efi_path(path, payload);
        status = read_file(ctx, path, program, maximum, &size);
        if (EFI_ERROR(status) || !size) {
#ifdef SIMPLE_GUEST_PROTOTYPE
            log_text("ERROR.SIMPLE_GUEST_IMAGE_READ\n");
#else
            log_text("ERROR.USER_IMAGE_READ\n");
#endif
            uefi_call_wrapper(bs->FreePool, 1, program);
            return -1;
        }
        boot.user_image.base = (UINTN)program;
        boot.user_image.size = size;
        boot.user_image_buffer.base = (UINTN)program;
        boot.user_image_buffer.size = maximum;
#ifdef SIMPLE_GUEST_PROTOTYPE
        log_text("BOOT.SIMPLE_GUEST_IMAGE_READY\n");
#else
        log_text("BOOT.USER_IMAGE_READY\n");
#endif
    }
#endif
    early_stage("EFI.LOAD_KERNEL");
    void *kernel_file = NULL;
    UINTN kernel_bytes = 0;
    struct syle_kernel_plan plan;
    status = uefi_call_wrapper(bs->AllocatePool, 3, EfiLoaderData,
                              SYLE_KERNEL_MAX_FILE, &kernel_file);
    if (EFI_ERROR(status)) { log_text("ERROR.KERNEL_FILE_ALLOC\n"); return -1; }
    efi_path(path, entry->kernel);
    status = read_file(ctx, path, kernel_file,
                       SYLE_KERNEL_MAX_FILE, &kernel_bytes);
    if (EFI_ERROR(status)) {
        log_text("ERROR.KERNEL_FILE_READ\n");
        uefi_call_wrapper(bs->FreePool, 1, kernel_file);
        return -1;
    }
    const struct syle_kernel_allocator allocator = {ctx, kernel_reserve, kernel_release};
    int prepared = syle_kernel_prepare(kernel_file, kernel_bytes, &allocator, &plan);
    if (prepared) {
        kernel_failure(ctx, prepared);
        uefi_call_wrapper(bs->FreePool, 1, kernel_file);
        return -1;
    }
    EFI_PHYSICAL_ADDRESS kernel_base = plan.base;
    uefi_call_wrapper(bs->FreePool, 1, kernel_file);
    boot.kernel_image.base = kernel_base;
    boot.kernel_image.size = plan.size;
    boot.kernel_entry = plan.entry;
    log_text("BOOT.KERNEL_LOADED base="); log_hex(kernel_base);
    log_text("BOOT.KERNEL_ENTRY="); log_hex(plan.entry);
#ifdef SYLE_UEFI_RUNTIME_PROFILE
    if (boot.mode == SYLE_BOOT_NORMAL && boot.runtime.slots > 1) {
        const UINTN bytes = SYLE_BOOT_SECOND_DISK_BYTES;
        EFI_PHYSICAL_ADDRESS base = UINT32_MAX;
        status = uefi_call_wrapper(bs->AllocatePages, 4, AllocateMaxAddress, EfiLoaderData,
                                   syle_boot_disk_bytes(boot.runtime.slots) / EFI_PAGE_SIZE, &base);
        if (EFI_ERROR(status)) { log_text("ERROR.SECOND_DISK_ALLOC\n"); return -1; }
        boot.second_disk = (struct syle_range){base, bytes};
        boot.second_disk_overlay = (struct syle_range){base + bytes, bytes};
        if (boot.runtime.slots == 3)
            boot.third_disk_overlay = (struct syle_range){base + 2 * bytes, bytes};
        UINTN used = 0;
        status = read_file(ctx, L"\\syle\\disk2.img", (void *)(UINTN)base, bytes, &used);
        if (EFI_ERROR(status) || used != bytes) {
            log_text("ERROR.SECOND_DISK_READ\n");
            return -1;
        }
        log_text("BOOT.SECOND_DISK_READY bytes="); log_hex(used);
    }
#endif
#if defined(SMP_TEST) || defined(SYLE_UEFI_RUNTIME_PROFILE)
    /* Reserve before the final memory-map/EBS transaction. No firmware AP
     * callback survives EBS; the kernel starts its AP with INIT/SIPI. */
#ifndef SMP_TEST
    if (boot.mode == SYLE_BOOT_NORMAL && boot.runtime.hosts != 1)
#endif
    {
        EFI_PHYSICAL_ADDRESS trampoline = 0xfffff;
        status = uefi_call_wrapper(bs->AllocatePages, 4, AllocateMaxAddress, EfiLoaderData, 1, &trampoline);
        if (EFI_ERROR(status) || !trampoline || trampoline >= 0x100000) {
            log_text("ERROR.AP_TRAMPOLINE_ALLOCATION\n");
            return -1;
        }
        boot.ap_trampoline = (struct syle_range){trampoline, EFI_PAGE_SIZE};
    }
#endif
    const struct syle_exit_ops exit_ops = {
        ctx, final_map, final_allocate, final_release, final_exit
    };
    struct syle_exit_result result;
    ctx->final_stage = FINAL_NONE;
    ctx->final_status = EFI_SUCCESS;
    early_stage("EFI.EXIT_BOOT_SERVICES_BEGIN");
    early_close();
    log_text("STAGE0.EXIT_BOOT_SERVICES_BEGIN\n");
    if (!syle_exit_services(&exit_ops, &result)) {
        __asm__ volatile ("cli" ::: "memory");
        boot.map_buffer.base = (UINTN)result.map;
        boot.map_buffer.size = result.capacity;
        boot.memory_map = (UINTN)result.map;
        boot.memory_map_bytes = result.bytes;
        boot.descriptor_size = result.stride;
        boot.descriptor_version = result.version;
        boot.boot_services_exited = 1;
        __asm__ volatile ("mov %%rsp,%0" : "=r"(boot.inherited_rsp));
        __asm__ volatile ("mov %%cr3,%0" : "=r"(boot.inherited_cr3));
        stage0_post_ebs();
    }
    final_failure(ctx, &result);
    if (!result.attempted) return -1;
    /* Firmware can be partially torn down after a failed ExitBootServices.
       Do not return to it or call other Boot Services on this fatal path. */
    __asm__ volatile ("cli" ::: "memory");
    for (;;) __asm__ volatile ("hlt");
}

static unsigned platform_select_entry(void *context, const struct syle_boot_config *config) {
    const struct efi_menu_io io = {context, platform_log, platform_key, platform_stall};
    return efi_menu_select(&io, config);
}

EFI_STATUS efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE *system) {
    EFI_BOOT_SERVICES *bs = system->BootServices;
    EFI_LOADED_IMAGE *loaded = NULL;
    EFI_GUID loaded_guid = LOADED_IMAGE_PROTOCOL;
    EFI_STATUS status;

    serial_init();
    early_open(image, system);
    console_init(bs);
    log_text("STAGE0.UEFI_ENTRY\n");
    log_text(console_available() ? "SCREEN.READY\n" : "SCREEN.UNAVAILABLE\n");
    log_text(uart_present ? "UART.READY\n" : "UART.UNAVAILABLE\n");
    status = uefi_call_wrapper(bs->HandleProtocol, 3, image, &loaded_guid, (void **)&loaded);
    if (EFI_ERROR(status)) { log_text("ERROR.LOADED_IMAGE\n"); return status; }
    log_text("IMAGE.BASE="); log_hex((UINTN)loaded->ImageBase);
    log_text("GDB.POST_EBS="); log_hex((UINTN)stage0_post_ebs);
    log_cpu();
    boot.magic = SYLE_BOOT_MAGIC;
    boot.version = SYLE_BOOT_VERSION;
    boot.size = sizeof(boot);
    boot.image.base = (UINTN)loaded->ImageBase;
    boot.image.size = loaded->ImageSize;
    boot.uart_present = uart_present;
    boot.inherited_stack_and_tables = 1;
    console_snapshot(&boot.framebuffer);
    EFI_GUID acpi1 = ACPI_TABLE_GUID, acpi2 = ACPI_20_TABLE_GUID;
    for (UINTN i = 0; i < system->NumberOfTableEntries; ++i) {
        EFI_CONFIGURATION_TABLE *t = &system->ConfigurationTable[i];
        if (CompareMem(&t->VendorGuid, &acpi2, sizeof acpi2) == 0) {
            boot.acpi_rsdp = (UINTN)t->VendorTable; boot.acpi_revision = 2;
        } else if (boot.acpi_revision != 2 &&
                   CompareMem(&t->VendorGuid, &acpi1, sizeof acpi1) == 0) {
            boot.acpi_rsdp = (UINTN)t->VendorTable; boot.acpi_revision = 1;
        }
    }

    platform_context.image = image;
    platform_context.system = system;
    const struct syle_boot_platform platform = {
        .context = &platform_context, .log = platform_log,
        .read_config = platform_config, .select_entry = platform_select_entry,
        .launch = platform_launch
    };
    early_stage("EFI.BOOT_MENU");
    syle_boot_run(&platform);
    early_stage("EFI.LAUNCH_FAILED");
    early_close();
    log_text("ERROR.BOOT_LAUNCH\n");
    /* Returning here is possible only before the first EBS attempt. */
    if (boot.ap_trampoline.size) {
        status = uefi_call_wrapper(bs->FreePages, 2, boot.ap_trampoline.base, 1);
        if (EFI_ERROR(status)) log_text("ERROR.AP_TRAMPOLINE_FREE\n");
        else boot.ap_trampoline = (struct syle_range){0};
    }
#ifdef SYLE_UEFI_RUNTIME_PROFILE
    if (boot.second_disk.size) {
        status = uefi_call_wrapper(bs->FreePages, 2, boot.second_disk.base,
                                   syle_boot_disk_bytes(boot.runtime.slots) / EFI_PAGE_SIZE);
        if (EFI_ERROR(status)) log_text("ERROR.SECOND_DISK_FREE\n");
        else {
            boot.second_disk = (struct syle_range){0};
            boot.second_disk_overlay = (struct syle_range){0};
            boot.third_disk_overlay = (struct syle_range){0};
        }
    }
#endif
    if (boot.kernel_image.base) {
        uefi_call_wrapper(bs->FreePages, 2, boot.kernel_image.base, boot.kernel_image.size / 4096);
        boot.kernel_image.base = boot.kernel_image.size = boot.kernel_entry = 0;
    }
    if (boot.user_image_buffer.base) {
        uefi_call_wrapper(bs->FreePool, 1, (void *)(UINTN)boot.user_image_buffer.base);
        boot.user_image_buffer.base = boot.user_image_buffer.size = 0;
        boot.user_image.base = boot.user_image.size = 0;
    }
    return EFI_LOAD_ERROR;
}
