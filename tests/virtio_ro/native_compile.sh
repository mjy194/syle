#!/bin/sh
# Produce a relocatable object. Callers localize the private ELF symbols.
set -eu
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
out=$1; shift
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mem="$here/../../krnl/mem"
# Rename only the definitions. The C++ service must call the public guarded
# entry points, including when a client attempts to free a leased page.
# The range overload calls allocate_between directly, outside the C ABI.
sed -E '
    s/^(extern "C" [[:alnum:]_]+ )pmm_([[:alnum:]_]+\()/\1pmm_raw_\2/
    /^namespace krnl::mem \{/i extern "C" bool pmm_owned_guard(void);
    /page svc::alloc\(zone range\) const noexcept \{/a\        if (!pmm_owned_guard()) return {};
' "$mem/memory.cpp" > "$tmp/memory.cpp"
grep -q 'if (!pmm_owned_guard())' "$tmp/memory.cpp"
cc "$@" -c "$here/native_candidate.c" -o "$tmp/guard.o"
for arg in "$@"; do
    shift
    case "$arg" in -std=c11) ;; *) set -- "$@" "$arg" ;; esac
done
c++ "$@" -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics \
    -fno-use-cxa-atexit -iquote "$mem" -c "$tmp/memory.cpp" -o "$tmp/memory.o"
ld -r "$tmp/guard.o" "$tmp/memory.o" -o "$out"
if nm -u "$out" | grep -q ' pmm_raw_'; then
    echo 'missing raw PMM definition' >&2; exit 1
fi
