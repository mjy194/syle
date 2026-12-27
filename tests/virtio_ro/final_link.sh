#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
repo=$(CDPATH= cd -- "$here/../.." && pwd)
: "${EFI_INC:=${EFI_PREFIX:-/workspace/shared/syle-deps/root/usr}/include/efi}"
test -r "$EFI_INC/efi.h" || { echo "GNU-EFI headers missing at $EFI_INC/efi.h" >&2; exit 1; }
EFI_INC=$(CDPATH= cd -- "$EFI_INC" && pwd)
: "${EFI_LIB:=${EFI_INC%/include/efi}/lib}"
export EFI_INC EFI_LIB LC_ALL=C
# The caller can retain the artifact; no original build directory is modified.
out=${1:?usage: final_link.sh NEW_OUTPUT_DIRECTORY}
if test -e "$out"; then echo 'choose a new output directory' >&2; exit 1; fi
mkdir -p "$out"
out=$(CDPATH= cd -- "$out" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
mkdir "$tmp/build"
flags='-std=c11 -O1 -ffreestanding -fshort-wchar -mno-red-zone -mgeneral-regs-only -fno-stack-protector -fno-stack-check -fno-asynchronous-unwind-tables -fno-unwind-tables -fno-pic -fno-pie -mcmodel=small -DSYLE_KERNEL -fno-lto -Wall -Wextra -Werror'
# shellcheck disable=SC2086
sh "$here/native_compile.sh" "$tmp/authority.raw.o" $flags
nm -g --defined-only "$tmp/authority.raw.o" | awk '$3 ~ /^(pmm_raw_|pmm_owned_|vlm_)/ {print $3}' > "$tmp/private"
test -s "$tmp/private"
objcopy --localize-symbols="$tmp/private" "$tmp/authority.raw.o" "$tmp/build/k-authority.o"
cmake -S "$repo" -B "$tmp/build" -G Ninja -DBUILD_TESTING=OFF -DSYLE_LINK_PROOF=ON \
    -DCMAKE_C_FLAGS=-fno-lto -DCMAKE_CXX_FLAGS=-fno-lto > "$out/build.log" 2>&1
cmake --build "$tmp/build" --target virtio_authority_proof --verbose >> "$out/build.log" 2>&1
cp "$tmp/build/authority-link-proof.elf" "$tmp/build/kernel.map" "$out/"
python3 -E "$here/final_link_check.py" "$tmp/build" "$out"
python3 -E "$here/capture_proof.py" "$out"
cc -std=c11 -Wall -Wextra -Werror "$here/wb_publish.c" "$here/wb_publish_test.c" -o "$tmp/fence_test"
"$tmp/fence_test"
echo "isolated final ELF link gates: PASS; $out/authority-link-proof.elf (NOT BOOTED)"
