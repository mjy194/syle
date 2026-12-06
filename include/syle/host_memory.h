#ifndef SYLE_HOST_MEMORY_H
#define SYLE_HOST_MEMORY_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif


/* Kernel-owned memory services. Initialization stays in the kernel.
 * Current allocator calls require the bootstrap CPU with interrupts disabled.
 * A service address does not transfer ownership of its underlying pages.
 * There is no firmware reclamation or concurrent allocator contract yet. */
#define PMM_PAGE_SIZE UINT64_C(4096)
#define PMM_DIRECT_MAP_LIMIT (UINT64_C(1) << 47)
struct pmm_stats {
    uint64_t usable_pages; /* after reservations; free + allocated */
    uint64_t free_pages;
    uint64_t allocated_pages;
};
/* Returns an aligned physical page, or 0. Does not touch/zero page contents. */
uint64_t pmm_alloc_page(void);
/* Exclusive CPU/4-level direct-map physical bound. */
uint64_t pmm_address_limit(void);
/* Physical address constraints, upper exclusive / lower inclusive. */
uint64_t pmm_alloc_page_below(uint64_t limit);
uint64_t pmm_alloc_page_above(uint64_t min);
/* Only a currently allocated page can be freed. Returns 1 on success, 0 on
 * misuse or exhausted extent metadata; failure leaves ownership unchanged. */
int pmm_free_page(uint64_t address);
struct pmm_stats pmm_get_stats(void);

uint64_t paging_root(void);
/* Only for admitted mapped RAM, after paging_init. Not a mapping operation. */
void *paging_phys_to_virt(uint64_t physical);
/* Map a physical MMIO region (including >4 GiB 64-bit PCI BARs) as supervisor
 * RW NX UC (PAT slot 3). Rejects RAM aliases. Returns virtual address or NULL. */
void *paging_map_mmio(uint64_t physical, size_t size);
void *paging_map_mmio_wc(uint64_t physical, size_t size);
void *paging_framebuffer_virt(void);
/* Diagnostic-only, BSP before AP start: turn an owned low trampoline page RX
 * and map an otherwise absent local APIC page UC. Reject RAM aliases. */
int paging_smp_prepare(uint64_t trampoline,uint64_t lapic);

/* Irreversible marker before issuing any INIT/SIPI, including failed starts. */
void paging_note_ap_start(void);
int paging_ap_start_attempted(void);
/* Read-only proof for one entire aligned page: current four-level host CR3,
 * matching translation, effective supervisor RW, and PAT slot zero WB.
 * No mapping creation. Caller keeps host tables/PAT/MTRRs immutable. */
int paging_page_rw_wb(uint64_t physical);

/* BSP only, interrupts off, current owned root, PGE/PCID off, before any AP start. For an
 * already populated dedicated code page: irreversibly revoke writing from
 * ALL physical aliases and flush the BSP TLB before an RX alias is published.
 * Huge aliases are split; unaligned/unmapped/unsupported contexts fail closed.
 * Caller must not recreate writable aliases or recycle the sealed page. This
 * is not a runtime JIT, writable remapping API, or multicore shootdown. */
int paging_seal_code_page(uint64_t physical);
#ifdef __cplusplus
}
#endif
#endif
