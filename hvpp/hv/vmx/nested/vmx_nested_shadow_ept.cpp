#include "vmx_nested_shadow_ept.hpp"

namespace syle::vmx {

    namespace {

        constexpr unsigned kWinEptPageBudget = 2560u;

        void abort_fatal(const vmx_nested_shadow_ept_io &io) noexcept {
            if (io.fatal_abort)
                io.fatal_abort(io.ctx);
        }

        bool alloc_table_page(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io, uint64_t &hpa_out,
                              uint64_t *&view_out) noexcept {
            if (!io.alloc_page || !io.map_page || !io.wb_page || !io.release_page)
                return false;
            if (st.pages >= kWinEptPageBudget)
                return false;
            const uint64_t p = io.alloc_page(io.ctx);
            if (!p)
                return false;
            if (io.is_forbidden_page && io.is_forbidden_page(io.ctx, p, io.vmcs_page))
                abort_fatal(io);
            uint64_t *v = io.map_page(io.ctx, p);
            if (!v || !io.wb_page(io.ctx, p)) {
                if (!io.release_page(io.ctx, p))
                    abort_fatal(io);
                return false;
            }
            for (unsigned i = 0; i < 512u; ++i)
                v[i] = 0;
            ++st.pages;
            hpa_out = p;
            view_out = v;
            return true;
        }

        void free_level(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io, uint64_t hpa,
                        unsigned level) noexcept {
            if (level) {
                uint64_t *t = io.map_page ? io.map_page(io.ctx, hpa) : nullptr;
                if (!t) {
                    abort_fatal(io);
                    return;
                }
                for (unsigned i = 0; i < 512u; ++i) {
                    if (t[i]) {
                        free_level(st, io, t[i] & ~UINT64_C(4095), level - 1u);
                        t[i] = 0;
                    }
                }
            }
            if (!st.pages || !io.release_page || !io.release_page(io.ctx, hpa)) {
                abort_fatal(io);
                return;
            }
            --st.pages;
        }

    }  // namespace

    bool win_ept_init(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io) noexcept {
        uint64_t root_hpa = 0;
        uint64_t *root_view = nullptr;
        if (!alloc_table_page(st, io, root_hpa, root_view))
            return false;
        st.root_hpa = root_hpa;
        st.eptp = root_hpa | 0x1eu;
        return true;
    }

    bool win_ept_reset(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io) noexcept {
        if (!st.root_hpa)
            return true;
        uint64_t *root = io.map_page ? io.map_page(io.ctx, st.root_hpa) : nullptr;
        if (!root) {
            abort_fatal(io);
            return false;
        }
        for (unsigned i = 0; i < 512u; ++i) {
            if (root[i]) {
                free_level(st, io, root[i] & ~UINT64_C(4095), 2u);
                root[i] = 0;
            }
        }
        return io.flush_ept && io.flush_ept(io.ctx, st.eptp);
    }

    void win_ept_drop(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io) noexcept {
        if (!st.root_hpa)
            return;
        if (!io.flush_ept || !io.flush_ept(io.ctx, st.eptp))
            abort_fatal(io);
        free_level(st, io, st.root_hpa, 3u);
        if (st.pages)
            abort_fatal(io);
        st.root_hpa = 0;
        st.eptp = 0;
    }

    bool windows_wb_ram(const vmx_nested_shadow_ept_io &io, const nested_ept_result &r) noexcept {
        if (!io.ram_page)
            return false;
        uint64_t hpa = 0;
        const uint64_t *view = nullptr;
        uint8_t perms = 0;
        return r.leaf_type == 6u && io.ram_page(io.ctx, r.l1_gpa, 1u, &hpa, &view, &perms) && hpa == r.hpa &&
               !(r.effective02 & ~perms);
    }

    bool win_ept_fill_2m(vmx_nested_win_ept_state &st, const vmx_nested_shadow_ept_io &io, uint64_t eptp12,
                         unsigned physical_bits, uint64_t base, const nested_ept_result &r) noexcept {
        if (!st.root_hpa || !io.map_page || !io.ram_page || !windows_wb_ram(io, r))
            return false;
        uint64_t *table = io.map_page(io.ctx, st.root_hpa);
        if (!table)
            return false;
        for (unsigned depth = 0; depth < 3u; ++depth) {
            const unsigned idx = static_cast<unsigned>((base >> (39u - 9u * depth)) & 511u);
            if (!table[idx]) {
                uint64_t child_hpa = 0;
                uint64_t *child_view = nullptr;
                if (!alloc_table_page(st, io, child_hpa, child_view))
                    return false;
                table[idx] = child_hpa | 7u;
                table = child_view;
            } else {
                table = io.map_page(io.ctx, table[idx] & ~UINT64_C(4095));
                if (!table)
                    return false;
            }
        }
        const unsigned leaf_idx = static_cast<unsigned>((base >> 12) & 511u);
        const uint64_t flags = (static_cast<uint64_t>(r.leaf_type) << 3) | (r.ignore_pat ? 0x40u : 0u);
        const uint64_t entry = r.hpa | r.effective02 | flags;
        if (table[leaf_idx]) {
            table[leaf_idx] = entry;
            return io.flush_ept && io.flush_ept(io.ctx, st.eptp);
        }
        table[leaf_idx] = entry;
        /* Pre-populate valid WB RAM siblings in the same 2 MiB PT page. */
        const nested_ept_policy policy{physical_bits, true, true};
        const uint64_t region = base & ~UINT64_C(0x1fffff);
        for (unsigned i = 0; i < 512u; ++i) {
            if (table[i])
                continue;
            const uint64_t g = region + (static_cast<uint64_t>(i) << 12);
            const nested_ept_result s =
                nested_ept_walk_memory_classified(eptp12, g, 1u, io.ram_page, io.ctx, &policy);
            if (s.status == NESTED_EPT_OK && s.leaf_resolved && windows_wb_ram(io, s)) {
                const uint64_t sf = (static_cast<uint64_t>(s.leaf_type) << 3) | (s.ignore_pat ? 0x40u : 0u);
                table[i] = s.hpa | s.effective02 | sf;
            }
        }
        return true;
    }

}  // namespace syle::vmx

extern "C" {

bool vmx_nested_win_ept_init(struct vmx_nested_win_ept_state *st, const struct vmx_nested_shadow_ept_io *io) {
    return st && io && syle::vmx::win_ept_init(*st, *io);
}

bool vmx_nested_win_ept_reset(struct vmx_nested_win_ept_state *st, const struct vmx_nested_shadow_ept_io *io) {
    return st && io && syle::vmx::win_ept_reset(*st, *io);
}

void vmx_nested_win_ept_drop(struct vmx_nested_win_ept_state *st, const struct vmx_nested_shadow_ept_io *io) {
    if (st && io)
        syle::vmx::win_ept_drop(*st, *io);
}

bool vmx_nested_windows_wb_ram(const struct vmx_nested_shadow_ept_io *io, const struct nested_ept_result *r) {
    return io && r && syle::vmx::windows_wb_ram(*io, *r);
}

bool vmx_nested_win_ept_fill_2m(struct vmx_nested_win_ept_state *st, const struct vmx_nested_shadow_ept_io *io,
                                uint64_t eptp12, unsigned physical_bits, uint64_t base,
                                const struct nested_ept_result *r) {
    return st && io && r && syle::vmx::win_ept_fill_2m(*st, *io, eptp12, physical_bits, base, *r);
}

}  // extern "C"
