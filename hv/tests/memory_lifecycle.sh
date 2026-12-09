#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
profile=${SYLE_MEMORY_TEST_PROFILE:-native}
defines=
if [ "$profile" = windows ]; then defines=-DSYLE_WINDOWS_GUEST; fi
${CXX:-c++} $defines -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 -c "$here/../../hvpp/mach/firmware_memory.cpp" -o "$tmp/memory.o"
${CC:-cc} $defines -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 -c "$here/../mach_profile.c" -o "$tmp/mach_profile.o"
${CXX:-c++} $defines -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 -c "$here/../../hvpp/vm/vmem/firmware_layout.cpp" -o "$tmp/layout.o"
${CXX:-c++} $defines -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 -c "$here/../../hvpp/vm/vcpu/state.cpp" -o "$tmp/state.o"
${CXX:-c++} $defines -std=c++20 -fno-exceptions -fno-rtti \
 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 "$here/../../hvpp/hv/hvmem.cpp" "$here/../../hvpp/mach/mach_mem.cpp" "$here/../../hvpp/vm/vmem/firmware_ram_access.cpp" "$here/../../hvpp/vm/vmem/vmem.cpp" "$here/../../hvpp/vm/vmem/vmem_regions.cpp" "$here/../../hvpp/mach/firmware_mem_binding.cpp" "$here/../../hvpp/vmm_memory.cpp" "$here/../../hvpp/hv/hv.cpp" "$here/../../hvpp/vm/vm.cpp" "$here/../../hvpp/vm/vclock.cpp" "$here/../../hvpp/vm/scheduler.cpp" "$here/../../hvpp/vm/exit_dispatch.cpp" "$here/../../hvpp/vmm.cpp" "$here/../../hvpp/tests/memory_lifecycle.cpp" "$here/../../hvpp/hv/host/page_resources.cpp" "$here/../../hvpp/hv/vmx/ept.cpp" "$here/../../hvpp/hv/vmx/vmx_backend.cpp" "$here/../../hvpp/vmm_cpu.cpp" "$here/../../hvpp/hv/hvcpu.cpp" "$tmp/state.o" "$tmp/memory.o" "$tmp/mach_profile.o" "$tmp/layout.o" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CXX:-c++} $defines -std=c++20 -ffreestanding -fno-exceptions -fno-rtti \
 -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables \
 -fno-builtin -Wall -Wextra -Werror -Os -c "$here/../../hvpp/hv/hvmem.cpp" -o "$tmp/owner.o"
if nm -u "$tmp/owner.o" | rg '__cxa|_Unwind|__gxx|_Znwm'; then
 echo 'unexpected C++ runtime dependency' >&2
 exit 1
fi
if nm "$tmp/owner.o" | rg '_GLOBAL__sub_I|__static_initialization'; then
 echo 'unexpected dynamic global initializer' >&2
 exit 1
fi
