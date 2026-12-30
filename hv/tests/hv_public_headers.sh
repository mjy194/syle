#!/bin/sh
# Consumer-only compile checks. No host, VMX/SVM, or failure paths are run.
set -eu
root=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

# Prove exportability without leaving the checkout as a potential include path.
cp -R "$root/include" "$tmp/public"
headers='hv hv_types domain vp'
test "$(find "$tmp/public/hv" -type f -name '*.hpp' -printf '%P\n' | LC_ALL=C sort | tr '\n' ' ')" = 'domain.hpp hv.hpp hv_types.hpp vp.hpp '
for name in $headers; do
    printf '#include <hv/%s.hpp>\n' "$name" > "$tmp/$name.cpp"
done

cat >> "$tmp/hv.cpp" <<'CPP'
using namespace syle;
static_assert(requires(hv &factory, syle::domain &domain, const hv_cpu_controls &controls) {
    factory.create_domain(domain, controls);
    factory.caps();
});
CPP
cat >> "$tmp/domain.cpp" <<'CPP'
using namespace syle;
static_assert(domain::kMaxCpus != 0);
static_assert(sizeof(domain) == 271168 && alignof(domain) == 64);
static_assert(requires(syle::domain &domain, uint64_t &observation, const stage2_table_ops &tables,
                       const stage2_control_ops &control) {
    domain.init_slat(48, tables, control, domain::mapping_policy{});
    domain.create_vp(0);
    domain.get_vp(0);
    domain.set_brkpt(0x2000, 0x1000, observation);
    domain.rm_brkpt(observation);
});
static_assert(requires(domain::slat_view &memory, hv_mmu_map &out) {
    memory.map(0x2000, 0x3000, 0x1000, 3, 6);
    memory.xlate(0x2000, out);
    memory.unmap(0x2000, 0x1000);
    memory.sync();
});
template<class V> concept exports_root = requires(V &memory) { memory.root_pa(); };
static_assert(!exports_root<domain::slat_view>);
static_assert(requires(syle::domain &domain) {
    domain.close();
});
CPP
cat >> "$tmp/vp.cpp" <<'CPP'
using namespace syle;
static_assert(requires(vp &cpu, hv_exit &exit, hv_gprs &regs) {
    cpu.run(exit);
    cpu.get_regs(regs);
    cpu.complete_io(exit.io.id, hv_io_reply{hv_io_outcome::ok, 0});
    cpu.io_pending();
});
CPP
cat >> "$tmp/hv_types.cpp" <<'CPP'
static_assert(syle::hv_io_kind::none != syle::hv_io_kind::pio);
static_assert(sizeof(syle::host_ops) > 0 && sizeof(syle::hv_exit) > 0);
CPP
for name in $headers; do
    ${CXX:-g++} -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics \
        -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only -Wall -Wextra -Werror \
        -I"$tmp/public" -fsyntax-only "$tmp/$name.cpp"
    ${CXX:-g++} -std=c++20 -ffreestanding -MM -I"$tmp/public" "$tmp/$name.cpp" > "$tmp/$name.d"
done

# One TU that includes only domain.hpp must link the out-of-line owner check;
# a different public header must not be needed to supply an inline definition.
cat > "$tmp/hvm_link.cpp" <<'CPP'
#include <hv/domain.hpp>
extern "C" bool syle_public_hvm_bound(syle::domain &domain, const syle::hv &host) noexcept {
    return domain.bound_to(host);
}
CPP
link_flags="-std=c++20 -O2 -ffreestanding -fno-exceptions -fno-rtti -fno-pic -fno-pie -ffunction-sections -fdata-sections"
${CXX:-g++} $link_flags -I"$tmp/public" -c "$tmp/hvm_link.cpp" -o "$tmp/hvm_link.o"
${CXX:-g++} $link_flags -I"$root/include" -c "$root/hvpp/hv/domain.cpp" -o "$tmp/domain.o"
${CXX:-g++} $link_flags -I"$root/include" -c "$root/hvpp/hv/slat.cpp" -o "$tmp/slat.o"
${CXX:-g++} $link_flags -I"$root/include" -c "$root/hvpp/hv/hv.cpp" -o "$tmp/hv.o"
${LD:-ld} --gc-sections -e syle_public_hvm_bound -o "$tmp/hvm_link.elf" "$tmp/hvm_link.o" "$tmp/domain.o" "$tmp/slat.o" "$tmp/hv.o"

# Compile the relocated private backend header first and on its own.
cat > "$tmp/backend_contract.cpp" <<CPP
#include "$root/hvpp/hv/backend/hv_backend.hpp"
using namespace syle;
struct incomplete_backend {};
static_assert(!detail::hv_backend<incomplete_backend>);
struct declaration_only_backend {
    struct cpu_state {};
    static constexpr hv_vendor vendor = hv_vendor::unknown;
    static hv_status probe(hv_caps &) noexcept;
    static hv_status enable_pcpu(uint32_t) noexcept;
    static hv_status disable_pcpu(uint32_t) noexcept;
    static hv_status mmu_init(const host_ops &, const hv_caps &, uint16_t, uint64_t &, uint64_t &) noexcept;
    static hv_status mmu_destroy(uint64_t) noexcept;
    static hv_status mmu_map(uint64_t, uint64_t, uint64_t, uint64_t, mem_perm) noexcept;
    static hv_status mmu_unmap(uint64_t, uint64_t, uint64_t) noexcept;
    static hv_status mmu_protect(uint64_t, uint64_t, uint64_t, mem_perm) noexcept;
    static hv_status mmu_flush(uint16_t, uint64_t) noexcept;
    static hv_status cpu_init(cpu_state &, uint32_t, uint64_t) noexcept;
    static hv_status cpu_destroy(cpu_state &) noexcept;
    static hv_status cpu_bind(cpu_state &, uint32_t) noexcept;
    static hv_status cpu_unbind(cpu_state &) noexcept;
    static hv_status cpu_get_regs(cpu_state &, hv_gprs &) noexcept;
    static hv_status cpu_set_regs(cpu_state &, const hv_gprs &) noexcept;
    static hv_status cpu_get_sregs(cpu_state &, hv_sregs &) noexcept;
    static hv_status cpu_set_sregs(cpu_state &, const hv_sregs &) noexcept;
    static hv_status cpu_get_msr(cpu_state &, uint32_t, uint64_t &) noexcept;
    static hv_status cpu_set_msr(cpu_state &, uint32_t, uint64_t) noexcept;
    static hv_status cpu_set_controls(cpu_state &, const hv_cpu_controls &) noexcept;
    static hv_status cpu_inject_event(cpu_state &, const hv_event &) noexcept;
    static hv_status cpu_request_irq_window(cpu_state &, bool) noexcept;
    static hv_status cpu_run(cpu_state &, hv_exit &) noexcept;
};
static_assert(detail::hv_backend<declaration_only_backend>);
static_assert(requires(hv_caps &caps) {
    { hv::probe<declaration_only_backend>(caps) } noexcept -> std::same_as<hv_status>;
});
CPP
${CXX:-g++} -std=c++20 -ffreestanding -fno-exceptions -fno-rtti -I"$root/include" -fsyntax-only "$tmp/backend_contract.cpp"

for name in hv guest_control; do
    printf '#include <syle/%s.h>\n' "$name" > "$tmp/$name.c"
    ${CC:-gcc} -std=c11 -ffreestanding -Wall -Wextra -Werror \
        -I"$tmp/public" -fsyntax-only "$tmp/$name.c"
done

python3 - "$tmp" $headers <<'PY'
import pathlib, re, shlex, sys
tmp = pathlib.Path(sys.argv[1]).resolve()
export = tmp / "public"
for name in sys.argv[2:]:
    text = (tmp / (name + ".d")).read_text()
    _, colon, dependencies = re.sub(r"\\\r?\n", " ", text).partition(":")
    if not colon:
        raise SystemExit("missing dependency list for " + name)
    deps = {pathlib.Path(p).resolve() for p in shlex.split(dependencies)}
    expected = export / "hv" / (name + ".hpp")
    if expected not in deps:
        raise SystemExit("missing exported dependency " + str(expected))
    for path in deps - {tmp / (name + ".cpp")}:
        try:
            relative = path.relative_to(export)
        except ValueError:
            raise SystemExit("dependency outside public include root: " + str(path))
        if relative.as_posix() == "syle/kernel_limits.h":
            continue
        if relative.parts[0] != "hv" or len(relative.parts) != 2:
            raise SystemExit("unexpected module in HV dependency closure: " + str(path))
PY
printf '%s\n' 'hv_public_headers (4 freestanding C++20 headers + 2 frozen C11 headers + isolated dependency closure + domain link): PASS'
