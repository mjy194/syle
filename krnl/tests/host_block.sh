#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 "$here/../devices/host_block.c" "$here/host_block.c" -o "$tmp/test"
"$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 "$here/block_view.c" -o "$tmp/block_view"
"$tmp/block_view"
for bdf in 0x10000u 0x30u; do
  ${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -Wno-missing-field-initializers -fsanitize=undefined -O2 \
  -ffunction-sections -fdata-sections -Wl,--gc-sections -DSYLE_PLATFORM_IOMMU_BDF=$bdf \
  "$here/vtd_platform_policy.c" -o "$tmp/vtd_policy"
 "$tmp/vtd_policy"
done
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 "$here/block_transfer_metadata.c" -o "$tmp/block_transfer_metadata"
"$tmp/block_transfer_metadata"
