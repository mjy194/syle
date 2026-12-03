#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -c "$root/hvpp/vm/devices/pic/masked.c" -o "$tmp/masked.o"
cc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -c "$root/hvpp/vm/devices/pit/channel2.c" -o "$tmp/channel2.o"
cc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -c "$root/hvpp/vm/devices/uart/model.c" -o "$tmp/uart_model.o"
cc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -c "$root/hvpp/vm/devices/uart/runtime.c" -o "$tmp/uart_rt.o"
cc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -c "$root/hvpp/vm/devices/pic/master.c" -o "$tmp/pic_master.o"
cc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -c "$root/hvpp/vm/devices/pit/channel0.c" -o "$tmp/pit0.o"
cc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -c "$root/hvpp/vm/devices/legacy_isa.c" -o "$tmp/legacy_isa.o"
c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
    "$root/hvpp/hv/hv.cpp" \
    "$root/hvpp/vm/vm.cpp" \
    "$root/hvpp/vm/vclock.cpp" \
    "$root/hvpp/vm/scheduler.cpp" \
    "$root/hvpp/vm/exit_dispatch.cpp" \
    "$root/hvpp/vmm.cpp" \
    "$root/hvpp/vmm_cpu.cpp" \
    "$root/hvpp/compat/cpu_bridge.cpp" \
    "$root/hvpp/compat/legacy_bridge.cpp" \
    "$root/hvpp/hv/hvcpu.cpp" \
    "$root/hvpp/vm/vcpu/state.cpp" \
    "$root/hvpp/vm/devices/vdev.cpp" \
    "$root/hvpp/vm/devices/pio_adapters.cpp" \
    "$root/hvpp/vm/devices/hpet.cpp" \
    "$root/hvpp/tests/arch_forward_chain.cpp" \
    "$tmp/masked.o" "$tmp/channel2.o" "$tmp/uart_model.o" "$tmp/uart_rt.o" \
    "$tmp/pic_master.o" "$tmp/pit0.o" "$tmp/legacy_isa.o" \
    -o "$tmp/test"
"$tmp/test"
