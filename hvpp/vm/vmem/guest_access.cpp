#include "guest_access.hpp"

namespace syle {

    namespace {

        void copy_bytes(void *dst, const void *src, size_t n) noexcept {
            auto *d = static_cast<uint8_t *>(dst);
            const auto *s = static_cast<const uint8_t *>(src);
            for (size_t i = 0u; i < n; ++i)
                d[i] = s[i];
        }

        bool resolve_region_hpa(const mem_region &r, uint64_t off, uint64_t &out_hpa) noexcept {
            if (r.backing.kind == backing_kind::contiguous) {
                out_hpa = r.backing.hpa + (off & ~UINT64_C(4095));
                return true;
            }
            if (r.backing.kind == backing_kind::pages && r.backing.resolve)
                return r.backing.resolve(r.backing.context, off & ~UINT64_C(4095), &out_hpa);
            return false;
        }

    }  // namespace

    bool guest_gpa_rw(vmem *mem, phys_to_virt_fn p2v, uint64_t gpa, void *buf, size_t len, bool write) noexcept {
        if (!mem || !p2v || !buf || len == 0u)
            return false;
        size_t done = 0u;
        while (done < len) {
            const uint64_t cur = gpa + done;
            if (cur < gpa)
                return false;
            const auto *r = mem->find(cur);
            if (!r || r->kind != region_kind::ram)
                return false;
            if (write && (r->permissions & 2u) == 0u)
                return false;
            if (!write && (r->permissions & 1u) == 0u)
                return false;
            const uint64_t off = cur - r->gpa;
            const size_t page_off = static_cast<size_t>(cur & 4095u);
            size_t chunk = 4096u - page_off;
            if (chunk > len - done)
                chunk = len - done;
            if (off + chunk > r->size)
                return false;
            uint64_t hpa = 0u;
            if (!resolve_region_hpa(*r, off, hpa))
                return false;
            void *page_va = p2v(hpa);
            if (!page_va)
                return false;
            auto *va = static_cast<uint8_t *>(page_va) + page_off;
            if (write)
                copy_bytes(va, static_cast<const uint8_t *>(buf) + done, chunk);
            else
                copy_bytes(static_cast<uint8_t *>(buf) + done, va, chunk);
            done += chunk;
        }
        return true;
    }

    bool guest_gpa_validate(vmem *mem, phys_to_virt_fn p2v, uint64_t gpa, size_t len, bool write) noexcept {
        if (!mem || !p2v || len == 0u)
            return false;
        size_t done = 0u;
        while (done < len) {
            const uint64_t cur = gpa + done;
            if (cur < gpa)
                return false;
            const auto *r = mem->find(cur);
            if (!r || r->kind != region_kind::ram)
                return false;
            if (write && (r->permissions & 2u) == 0u)
                return false;
            if (!write && (r->permissions & 1u) == 0u)
                return false;
            const uint64_t off = cur - r->gpa;
            const size_t page_off = static_cast<size_t>(cur & 4095u);
            size_t chunk = 4096u - page_off;
            if (chunk > len - done)
                chunk = len - done;
            if (off + chunk > r->size)
                return false;
            uint64_t hpa = 0u;
            if (!resolve_region_hpa(*r, off, hpa))
                return false;
            if (!p2v(hpa))
                return false;
            done += chunk;
        }
        return true;
    }

    bool guest_gva_to_gpa(vmem *mem, phys_to_virt_fn p2v, uint64_t cr0, uint64_t cr3, uint64_t gva,
                          uint64_t &out_gpa) noexcept {
        if ((cr0 & UINT64_C(0x80000000)) == 0u || cr3 == 0u) {
            out_gpa = gva;
            return true;
        }
        uint64_t table = cr3 & UINT64_C(0x000ffffffffff000);
        const unsigned shifts[4] = {39u, 30u, 21u, 12u};
        for (unsigned lvl = 0u; lvl < 4u; ++lvl) {
            const uint64_t idx = (gva >> shifts[lvl]) & 0x1ffu;
            uint64_t pte = 0u;
            if (!guest_gpa_rw(mem, p2v, table + idx * 8u, &pte, 8u, false) || (pte & 1u) == 0u)
                return false;
            if (lvl == 1u && (pte & (UINT64_C(1) << 7)) != 0u) {
                out_gpa = (pte & UINT64_C(0x000fffffc0000000)) | (gva & UINT64_C(0x3fffffff));
                return true;
            }
            if (lvl == 2u && (pte & (UINT64_C(1) << 7)) != 0u) {
                out_gpa = (pte & UINT64_C(0x000fffffffe00000)) | (gva & UINT64_C(0x1fffff));
                return true;
            }
            if (lvl == 3u) {
                out_gpa = (pte & UINT64_C(0x000ffffffffff000)) | (gva & 0xfffu);
                return true;
            }
            table = pte & UINT64_C(0x000ffffffffff000);
        }
        return false;
    }

    bool guest_gva_validate(vmem *mem, phys_to_virt_fn p2v, uint64_t gva, size_t len, bool write,
                            const hv_sregs &sregs) noexcept {
        if (len == 0u)
            return false;
        size_t done = 0u;
        while (done < len) {
            const uint64_t cur = gva + done;
            if (cur < gva)
                return false;
            const size_t page_off = static_cast<size_t>(cur & 4095u);
            size_t chunk = 4096u - page_off;
            if (chunk > len - done)
                chunk = len - done;
            uint64_t gpa = 0u;
            if (!guest_gva_to_gpa(mem, p2v, sregs.cr0, sregs.cr3, cur, gpa))
                return false;
            if (!guest_gpa_validate(mem, p2v, gpa, chunk, write))
                return false;
            done += chunk;
        }
        return true;
    }

    bool guest_gva_rw(vmem *mem, phys_to_virt_fn p2v, uint64_t gva, void *buf, size_t len, bool write,
                      const hv_sregs &sregs) noexcept {
        if (!buf || len == 0u)
            return false;
        if (!guest_gva_validate(mem, p2v, gva, len, write, sregs))
            return false;
        size_t done = 0u;
        while (done < len) {
            const uint64_t cur = gva + done;
            const size_t page_off = static_cast<size_t>(cur & 4095u);
            size_t chunk = 4096u - page_off;
            if (chunk > len - done)
                chunk = len - done;
            uint64_t gpa = 0u;
            if (!guest_gva_to_gpa(mem, p2v, sregs.cr0, sregs.cr3, cur, gpa))
                return false;
            if (!guest_gpa_rw(mem, p2v, gpa, static_cast<uint8_t *>(buf) + done, chunk, write))
                return false;
            done += chunk;
        }
        return true;
    }

    bool guest_gva_prepare_write(vmem *mem, phys_to_virt_fn p2v, uint64_t gva, size_t len, const hv_sregs &sregs,
                                 vcpu::write_span &out) noexcept {
        out = {};
        if (!mem || !p2v || len == 0u || len > 8u)
            return false;
        size_t done = 0u;
        while (done < len) {
            if (out.count >= 2u) {
                out = {};
                return false;
            }
            const uint64_t cur = gva + done;
            if (cur < gva) {
                out = {};
                return false;
            }
            const size_t page_off = static_cast<size_t>(cur & 4095u);
            size_t chunk = 4096u - page_off;
            if (chunk > len - done)
                chunk = len - done;
            uint64_t gpa = 0u;
            if (!guest_gva_to_gpa(mem, p2v, sregs.cr0, sregs.cr3, cur, gpa)) {
                out = {};
                return false;
            }
            const auto *r = mem->find(gpa);
            if (!r || r->kind != region_kind::ram || (r->permissions & 2u) == 0u) {
                out = {};
                return false;
            }
            const uint64_t off = gpa - r->gpa;
            if (off + chunk > r->size) {
                out = {};
                return false;
            }
            uint64_t hpa = 0u;
            if (!resolve_region_hpa(*r, off, hpa)) {
                out = {};
                return false;
            }
            void *page_va = p2v(hpa);
            if (!page_va) {
                out = {};
                return false;
            }
            out.ptr[out.count] = static_cast<uint8_t *>(page_va) + page_off;
            out.len[out.count] = chunk;
            ++out.count;
            done += chunk;
        }
        return out.count > 0u;
    }

}  // namespace syle
