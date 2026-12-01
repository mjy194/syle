#include "../include/syle/boot_platform.h"

static void copy(char *to, const char *from, size_t size) {
    for (size_t i = 0; i < size; ++i) to[i] = from[i];
    to[size] = 0;
}
static int equal(const char *p, size_t n, const char *s) {
    size_t i = 0;
    while (s[i]) {
        if (i == n || p[i] != s[i]) return 0;
        ++i;
    }
    return i == n;
}
static int space(char c) { return c == ' ' || c == '\t'; }
static int copy_value(char *dest, size_t capacity, const char *text, size_t n) {
    if (!n || n >= capacity) return -1;
    for (size_t i = 0; i < n; ++i)
        if ((unsigned char)text[i] < 32 || (unsigned char)text[i] > 126) return -1;
    copy(dest, text, n);
    return 0;
}
static int identifier(char *dest, const char *text, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        char c = text[i];
        if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '-' && c != '_') return -1;
    }
    return copy_value(dest, SYLE_BOOT_ID_LIMIT + 1, text, n);
}
static int file_path(char *dest, const char *text, size_t n) {
    if (n < 2 || text[0] != '/') return -1;
    size_t component = 1;
    for (size_t i = 1; i <= n; ++i) {
        if (i == n || text[i] == '/') {
            size_t len = i - component;
            if (!len || equal(text + component, len, ".") || equal(text + component, len, "..")) return -1;
            component = i + 1;
        } else if (text[i] == '\\' || text[i] == ':') return -1;
    }
    return copy_value(dest, SYLE_BOOT_PATH_LIMIT + 1, text, n);
}
static int entry_field(struct syle_boot_entry *e, const char *key, size_t k,
                       const char *value, size_t n, unsigned *seen) {
    unsigned bit;
    if (equal(key, k, "title")) {
        bit = 1;
        if (copy_value(e->title, sizeof e->title, value, n)) return -1;
    } else if (equal(key, k, "kernel")) {
        bit = 2;
        if (file_path(e->kernel, value, n)) return -1;
    } else if (equal(key, k, "payload")) {
        bit = 4;
        if (file_path(e->payload, value, n)) return -1;
    } else if (equal(key, k, "mode")) {
        bit = 8;
        if (equal(value, n, "normal")) e->mode = SYLE_BOOT_NORMAL;
        else if (equal(value, n, "diagnostic")) e->mode = SYLE_BOOT_DIAGNOSTIC;
        else return -1;
    } else return -1;
    if (*seen & bit) return -1;
    *seen |= bit;
    return 0;
}
void syle_boot_defaults(struct syle_boot_config *out) {
    for (size_t i = 0; i < sizeof *out; ++i) ((unsigned char *)out)[i] = 0;
    out->count = 2;
    out->entries[0] = (struct syle_boot_entry){"normal", "Start Syle management", "/syle/krnl.elf", "", SYLE_BOOT_NORMAL};
    out->entries[1] = (struct syle_boot_entry){"diagnostic", "Diagnostic halt", "/syle/krnl.elf", "", SYLE_BOOT_DIAGNOSTIC};
    out->mode = SYLE_BOOT_NORMAL;
    out->timeout_seconds = 3;
    copy(out->title, "Syle", 4);
}
int syle_boot_parse(const char *text, size_t size, struct syle_boot_config *out) {
    if (!out || (!text && size) || size > SYLE_BOOT_CONFIG_LIMIT) return -1;
    struct syle_boot_config parsed;
    syle_boot_defaults(&parsed);
    unsigned seen = 0, fields = 0;
    char default_id[SYLE_BOOT_ID_LIMIT + 1] = "";
    struct syle_boot_entry *entry = NULL;
    for (size_t at = 0; at < size;) {
        size_t start = at;
        while (at < size && text[at] != '\n') {
            unsigned char c = (unsigned char)text[at];
            if ((c < 32 && c != '\t' && c != '\r') || c > 126) return -1;
            ++at;
        }
        size_t end = at;
        if (at < size) ++at;
        if (end > start && text[end - 1] == '\r') --end;
        while (start < end && space(text[start])) ++start;
        while (end > start && space(text[end - 1])) --end;
        if (start == end || text[start] == '#') continue;
        if (text[start] == '[') {
            if (end - start < 9 || !equal(text + start, 7, "[entry ") || text[end-1] != ']') return -1;
            if (!entry) parsed.count = 0;
            else if ((fields & 3) != 3) return -1;
            if (parsed.count == SYLE_BOOT_ENTRY_LIMIT) return -1;
            entry = &parsed.entries[parsed.count];
            *entry = (struct syle_boot_entry){0};
            size_t n = end - start - 8;
            if (identifier(entry->id, text + start + 7, n)) return -1;
            for (unsigned i = 0; i < parsed.count; ++i)
                if (equal(entry->id, n, parsed.entries[i].id)) return -1;
            ++parsed.count;
            fields = 0;
            continue;
        }
        size_t split = start;
        while (split < end && text[split] != '=') ++split;
        if (split == end) return -1;
        size_t key_end = split, val = split + 1;
        while (key_end > start && space(text[key_end - 1])) --key_end;
        while (val < end && space(text[val])) ++val;
        if (entry) {
            if (entry_field(entry, text + start, key_end - start, text + val, end - val, &fields)) return -1;
            continue;
        }
        unsigned bit;
        if (equal(text + start, key_end - start, "default")) {
            bit = 1;
            if (identifier(default_id, text + val, end - val)) return -1;
        } else if (equal(text + start, key_end - start, "timeout")) {
            bit = 2;
            if (val == end) return -1;
            unsigned n = 0;
            for (size_t i = val; i < end; ++i) {
                if (text[i] < '0' || text[i] > '9' || n > 30) return -1;
                n = n * 10 + (unsigned)(text[i] - '0');
            }
            if (n > 30) return -1;
            parsed.timeout_seconds = n;
        } else if (equal(text + start, key_end - start, "title")) {
            bit = 4;
            if (end == val || end - val > SYLE_BOOT_TITLE_LIMIT) return -1;
            for (size_t i = val; i < end; ++i)
                if ((unsigned char)text[i] < 32 || (unsigned char)text[i] > 126) return -1;
            copy(parsed.title, text + val, end - val);
        } else if (equal(text + start, key_end - start, "host_cpus")) {
            bit = 8;
            if (!equal(text + val, end - val, "auto")) {
                unsigned n = 0;
                for (size_t i = val; i < end; ++i) {
                    if (text[i] < '0' || text[i] > '9' || n > 128) return -1;
                    n = n * 10 + (unsigned)(text[i] - '0');
                }
                if (!n || n > 128) return -1;
                parsed.host_cpus = n;
            }
        } else if (equal(text + start, key_end - start, "restart")) {
            bit = 16;
            if (equal(text + val, end - val, "host")) parsed.restart_host = 1;
            else if (!equal(text + val, end - val, "guest")) return -1;
        } else return -1;
        if (seen & bit) return -1;
        seen |= bit;
    }
    if (entry && (fields & 3) != 3) return -1;
    if (default_id[0]) {
        size_t n = 0;
        while (default_id[n]) ++n;
        unsigned i = 0;
        while (i < parsed.count && !equal(default_id, n, parsed.entries[i].id)) ++i;
        if (i == parsed.count) return -1;
        parsed.selected = i;
    }
    parsed.mode = parsed.entries[parsed.selected].mode;
    *out = parsed;
    return 0;
}
