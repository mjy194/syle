#include "backend.h"
#define N 128u

struct desc {
        uint64_t addr;
        uint32_t len;
        uint16_t flags, next;
};

static uint64_t le(const uint8_t *p, unsigned n) {
    uint64_t v = 0;
    for (unsigned i = 0; i < n; i++)
        v |= (uint64_t)p[i] << (i * 8);
    return v;
}

static void put(uint8_t *p, uint64_t v, unsigned n) {
    for (unsigned i = 0; i < n; i++)
        p[i] = (uint8_t)(v >> (i * 8));
}

static bool overlap(uint64_t a, uint64_t n, uint64_t b, uint64_t m) {
    return a < b + m && b < a + n;
}

static bool span(struct vro *s, uint64_t a, size_t n, bool w) {
    return n && a <= UINT64_MAX - n && s->io.admit(s->io.ctx, a, n, w);
}

static int fail(struct vro *s) {
    s->failed = true;
    s->busy = false;
    return -1;
}

bool vro_init(struct vro *s, struct vro_io io, const uint8_t *disk, size_t size, uint32_t pfn) {
    if (!s)
        return false;
    *s = vro{};
    s->io = io;
    s->disk = disk;
    s->disk_size = size;
    s->base = (uint64_t)pfn << 12;
    s->failed = true;
    if (!io.admit || !io.read || !io.write || !io.release || !disk || !size || size % 512 || !pfn)
        return false;
    if (!span(s, s->base, 8192, false) || !span(s, s->base, 8192, true))
        return false;
    s->failed = false;
    return true;
}

bool vro_init_rw(struct vro *s, struct vro_io io, struct vro_block_ops block, uint32_t pfn) {
    if (!s)
        return false;
    *s = vro{};
    s->io = io;
    s->block = block;
    s->base = (uint64_t)pfn << 12;
    s->failed = true;
    s->rw = true;
    if (!io.admit || !io.read || !io.write || !io.release || !block.read || !block.write || !block.flush ||
        !block.sectors || block.sectors > UINT64_MAX / 512 || !pfn)
        return false;
    if (!span(s, s->base, 8192, false) || !span(s, s->base, 8192, true))
        return false;
    s->failed = false;
    return true;
}

int vro_poll(struct vro *s) {
    uint8_t b[16], h[16], seen[N] = {0}, status = 0, element[8];
    struct desc d[N];
    unsigned count = 0, head, cur;
    uint64_t total = 0, data = 0, sector, offset = 0, remaining = 0;
    bool writable = false;
    uint32_t kind, used = 0;
    if (!s || s->failed)
        return -1;
    if (s->busy)
        return fail(s);
    s->busy = true;
    if (!s->io.read(s->io.ctx, s->base + 16 * N, b, 4))
        return fail(s);
    /* Accept both interrupt-driven (0) and no-interrupt/polling (1) avail flags. */
    if ((le(b, 2) & ~1u) != 0u)
        return fail(s);
    uint16_t pending = (uint16_t)((uint16_t)le(b + 2, 2) - s->index);
    if (!pending) {
        s->busy = false;
        return 0;
    }
    if (pending > N)
        return fail(s);
    if (!s->io.read(s->io.ctx, s->base + 16 * N + 4 + 2 * (s->index % N), b, 2))
        return fail(s);
    head = cur = (unsigned)le(b, 2);
    do {
        if (cur >= N || seen[cur] || count >= N)
            return fail(s);
        seen[cur] = 1;
        if (!s->io.read(s->io.ctx, s->base + 16 * cur, b, 16))
            return fail(s);
        struct desc x = {le(b, 8), (uint32_t)le(b + 8, 4), (uint16_t)le(b + 12, 2), (uint16_t)le(b + 14, 2)};
        if (x.flags & ~3u || !span(s, x.addr, x.len, (x.flags & 2) != 0))
            return fail(s);
        if (overlap(x.addr, x.len, s->base, 8192))
            return fail(s);
        if (writable && !(x.flags & 2))
            return fail(s);
        writable |= (x.flags & 2) != 0;
        total += x.len;
        if (total > UINT64_C(0x100000000))
            return fail(s);
        d[count++] = x;
        cur = x.next;
    } while (d[count - 1].flags & 1);
    if (count < 2 || d[0].len != 16 || (d[0].flags & 2) || d[count - 1].len != 1 || !(d[count - 1].flags & 2))
        return fail(s);
    if (!s->io.read(s->io.ctx, d[0].addr, h, 16))
        return fail(s);
    kind = (uint32_t)le(h, 4);
    sector = le(h + 8, 8);
    /* IN scatters consecutive disk bytes in descriptor order. A driver can
     * reuse a destination page. Keep the header and status disjoint from
     * writable buffers, and validate every descriptor before the first write. */
    for (unsigned i = 1; i < count; i++) {
        for (unsigned j = 0; j < i; j++) {
            if (!((d[i].flags | d[j].flags) & 2))
                continue;
            if (s->rw && kind == 0 && j > 0 && i < count - 1)
                continue;
            if (overlap(d[i].addr, d[i].len, d[j].addr, d[j].len))
                return fail(s);
        }
    }
    for (unsigned i = 1; i + 1 < count; i++) {
        data += d[i].len;
        if ((kind == 0 || kind == 8) && !(d[i].flags & 2))
            return fail(s);
        if (kind == 1 && (d[i].flags & 2))
            return fail(s);
    }
    if (data > UINT32_MAX - 1)
        return fail(s);
    uint64_t total_sectors = s->rw ? s->block.sectors : (s->disk_size / 512);
    if (kind == 0) {
        if (!data || data % 512 || sector > total_sectors || data / 512 > total_sectors - sector)
            status = 1;
        else {
            remaining = data;
            offset = sector * 512;
        }
    } else if (kind == 1) {
        if (!s->rw || !data || data % 512 || sector > total_sectors || data / 512 > total_sectors - sector)
            status = 1;
        else {
            remaining = data;
            offset = sector * 512;
        }
    } else if (kind == 4) {
        if (!s->rw)
            status = 2;
        else if (data != 0)
            status = 1;
        else if (!s->block.flush(s->block.ctx))
            status = 1;
    } else if (kind == 8) {
        if (data < 20)
            status = 1;
        else
            remaining = 20;
    } else
        status = 2;
    /* Snapshot/admission complete before first mutation. Failed stores are terminal,
     * including used.idx failures that might already have published completion. */
    static const uint8_t id_ro[20] = {'S', 'Y', 'L', 'E', '-', 'R', 'E', 'A', 'D', 'O',
                                      'N', 'L', 'Y', '-', 'D', 'I', 'S', 'K', '-', '1'};
    static const uint8_t id_rw[20] = {'S', 'Y', 'L', 'E', '-', 'P', 'E', 'R', 'S', 'I',
                                      'S', 'T', '-', 'D', 'I', 'S', 'K', '-', '0', '1'};
    const uint8_t *id = s->rw ? id_rw : id_ro;
    bool prefix = true;
    if (status == 0 && s->rw && (kind == 0 || kind == 1)) {
        uint8_t sec_buf[512];
        const bool use_batch = s->block.batch_transfer && s->block.batch_bytes && s->block.batch_sectors >= 2u;
        uint8_t *buf = use_batch ? s->block.batch_bytes : sec_buf;
        const uint32_t max_buf_bytes = use_batch ? (s->block.batch_sectors * 512u) : 512u;
        uint32_t buf_pos = 0, buf_len = 0;
        uint64_t cur_lba = sector;
        for (unsigned i = 1; i + 1 < count; i++) {
            uint32_t left = d[i].len;
            uint64_t gaddr = d[i].addr;
            while (left > 0 && remaining > 0) {
                uint32_t chunk = 0;
                if (kind == 0) {
                    if (buf_pos == buf_len) {
                        uint64_t rem_secs = remaining / 512u;
                        unsigned req_secs = use_batch ? (rem_secs > s->block.batch_sectors ? s->block.batch_sectors
                                                                                           : (unsigned)rem_secs)
                                                      : 1u;
                        bool ok = use_batch ? s->block.batch_transfer(s->block.ctx, false, cur_lba, req_secs, buf)
                                            : s->block.read(s->block.ctx, cur_lba, buf);
                        if (!ok) {
                            status = 1;
                            break;
                        }
                        cur_lba += req_secs;
                        buf_pos = 0;
                        buf_len = req_secs * 512u;
                    }
                    chunk = buf_len - buf_pos;
                    if (chunk > left)
                        chunk = left;
                    if (chunk > remaining)
                        chunk = (uint32_t)remaining;
                    if (!s->io.write(s->io.ctx, gaddr, buf + buf_pos, chunk))
                        return fail(s);
                    buf_pos += chunk;
                } else {
                    if (buf_len == 0) {
                        uint64_t rem_secs = remaining / 512u;
                        unsigned req_secs = use_batch ? (rem_secs > s->block.batch_sectors ? s->block.batch_sectors
                                                                                           : (unsigned)rem_secs)
                                                      : 1u;
                        buf_len = req_secs * 512u;
                        if (buf_len > max_buf_bytes)
                            buf_len = max_buf_bytes;
                        buf_pos = 0;
                    }
                    chunk = buf_len - buf_pos;
                    if (chunk > left)
                        chunk = left;
                    if (chunk > remaining)
                        chunk = (uint32_t)remaining;
                    if (!s->io.read(s->io.ctx, gaddr, buf + buf_pos, chunk))
                        return fail(s);
                    buf_pos += chunk;
                    if (buf_pos == buf_len) {
                        unsigned req_secs = buf_len / 512u;
                        bool ok = use_batch ? s->block.batch_transfer(s->block.ctx, true, cur_lba, req_secs, buf)
                                            : s->block.write(s->block.ctx, cur_lba, buf);
                        if (!ok) {
                            status = 1;
                            break;
                        }
                        cur_lba += req_secs;
                        buf_pos = 0;
                        buf_len = 0;
                    }
                }
                gaddr += chunk;
                left -= chunk;
                remaining -= chunk;
                if (kind == 0 && prefix)
                    used += chunk;
            }
            if (status != 0)
                break;
        }
    } else {
        for (unsigned i = 1; i + 1 < count; i++) {
            uint32_t n = remaining < d[i].len ? (uint32_t)remaining : d[i].len;
            if (n) {
                const uint8_t *src = kind == 8 ? id + (20 - remaining) : s->disk + offset;
                if (!s->io.write(s->io.ctx, d[i].addr, src, n))
                    return fail(s);
                remaining -= n;
                offset += n;
            }
            if (d[i].flags & 2) {
                if (prefix)
                    used += n;
                if (n < d[i].len)
                    prefix = false;
            }
        }
    }
    if (!s->io.write(s->io.ctx, d[count - 1].addr, &status, 1))
        return fail(s);
    if (prefix)
        used++;
    put(element, head, 4);
    put(element + 4, used, 4);
    if (!s->io.write(s->io.ctx, s->base + 4096 + 4 + 8 * (s->index % N), element, 8))
        return fail(s);
    s->io.release(s->io.ctx);
    put(b, (uint16_t)(s->index + 1), 2);
    if (!s->io.write(s->io.ctx, s->base + 4096 + 2, b, 2))
        return fail(s);
    s->index++;
    // Pair with the driver's interrupt enable followed by its used.idx check.
    // The earlier release orders ring writes, but cannot order this Store -> Load.
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (!s->io.read(s->io.ctx, s->base + 16 * N, b, 2) || (le(b, 2) & ~1u) != 0u)
        return fail(s); // Completion is already visible. Never replay the request.
    s->notify_completion = (le(b, 2) & 1u) == 0;
    s->busy = false;
    return 1;
}
