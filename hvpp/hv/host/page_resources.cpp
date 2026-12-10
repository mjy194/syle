#include "page_resources.h"

#include "../vmx/ept.hpp"

namespace {
    constexpr uint64_t page_size = 4096;

    unsigned hash(uint64_t page, unsigned bits) {
        return static_cast<unsigned>(((page >> 12) * UINT64_C(11400714819323198485)) >> (64 - bits));
    }
}  // namespace

namespace syle::host {
    bool owned_pages::contains(uint64_t page) const noexcept {
        if (!valid() || !page || (page & (page_size - 1)))
            return false;
        const unsigned count = 1u << _bits;
        unsigned at = hash(page, _bits);
        for (unsigned n = 0; n < count; ++n, at = (at + 1) & (count - 1)) {
            if (!_slots[at])
                return false;
            if (_slots[at] == page)
                return true;
        }
        return false;
    }

    bool owned_pages::record(uint64_t page) noexcept {
        if (!valid() || !page || (page & (page_size - 1)))
            return false;
        const unsigned count = 1u << _bits;
        unsigned at = hash(page, _bits);
        for (unsigned n = 0; n < count; ++n, at = (at + 1) & (count - 1)) {
            if (_slots[at] == page)
                return false;
            if (!_slots[at]) {
                _slots[at] = page;
                return true;
            }
        }
        return false;
    }

    void *page_allocator::map(const sg_memory_ops &ops, uint64_t page) noexcept {
        if (!ops.map)
            return nullptr;
        void *address = ops.map(ops.context, page);
        return address && !(reinterpret_cast<uintptr_t>(address) & (page_size - 1)) ? address : nullptr;
    }

    void *page_allocator::allocate(uint64_t &slot) noexcept {
        if (_quarantined || slot || !_pages.valid() || _bits < 32 || _bits > 52 || !_ops.allocate || !_ops.map ||
            !_ops.writeback)
            return nullptr;
        const uint64_t page = _ops.allocate(_ops.context);
        if (!page)
            return nullptr;
        if ((page & (page_size - 1)) || page > ((UINT64_C(1) << _bits) - page_size) || !_pages.record(page)) {
            _quarantined = true;
            _rejected = page;
            return nullptr;
        }
        slot = page;
        if (!_ops.writeback(_ops.context, page))
            return nullptr;
        auto *bytes = static_cast<unsigned char *>(map(_ops, page));
        if (!bytes)
            return nullptr;
        for (unsigned i = 0; i < page_size; ++i)
            bytes[i] = 0;
        return bytes;
    }
}  // namespace syle::host

bool hv_page_contains(const uint64_t *slots, unsigned bits, uint64_t page) {
    // Read-only operation; the shared record is also consumed by C callers.
    return syle::host::owned_pages(const_cast<uint64_t *>(slots), bits).contains(page);
}

bool hv_page_record(uint64_t *slots, unsigned bits, uint64_t page) {
    return syle::host::owned_pages(slots, bits).record(page);
}

void *hv_page_map(const sg_memory_ops *ops, uint64_t page) {
    return ops ? syle::host::page_allocator::map(*ops, page) : nullptr;
}

void *hv_page_allocate(const sg_memory_ops *ops, unsigned bits, uint64_t *slots, unsigned hash_bits, bool *quarantined,
                       uint64_t *rejected, uint64_t *slot) {
    if (!ops || !quarantined || !rejected || !slot)
        return nullptr;
    return syle::host::page_allocator(*ops, syle::host::owned_pages(slots, hash_bits), bits, *quarantined, *rejected)
        .allocate(*slot);
}

bool hv_ept_leaf(uint64_t address, unsigned bits, unsigned shift, unsigned permissions, unsigned memory_type,
                 uint64_t *entry) {
    return entry && syle::vmx::ept::leaf(address, bits, shift, permissions, memory_type, *entry);
}
