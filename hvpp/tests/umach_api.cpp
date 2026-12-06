#include "../mach/umach.hpp"

#include <cassert>
#include <type_traits>

using syle::mach::acpi;
using syle::mach::stor;
using syle::mach::uconf;
using syle::mach::umach;

#if defined(SYLE_VM_PROFILE_H) || defined(SYLE_LINUX_HOST_CLOCK_RUNTIME_H)
#error "umach.hpp must not pull legacy C definitions into clients"
#endif

static_assert(uconf{}.valid());
static_assert(uconf{.vcpus = 128}.valid());
static_assert(!uconf{.vcpus = 0}.valid() && !uconf{.vcpus = 129}.valid());
static_assert(!uconf{.acpi_mode = static_cast<acpi>(2)}.valid());
static_assert(!uconf{.stor_mode = static_cast<stor>(2)}.valid());
static_assert(!std::is_copy_constructible_v<umach> && !std::is_move_constructible_v<umach>);

void test_umach_api() {
    umach first, second;
    assert(!first.ready() && !first.faulted());
    assert(!first.setup() && !first.quiesce() && !first.flush() && !first.set_stor(stor::nvme));
    assert(first.reap());
    assert(!first.conf({.vcpus = 129}) && !first.faulted());

    const uconf cfg{acpi::full, stor::virtio, 64, 0x100000000ull, 7, true, true, true,
                    true, true, true, true};
    assert(first.conf(cfg) && !first.conf(cfg) && !first.ready());
    assert(first.cur_conf().gen == 7 && first.cur_conf().vcpus == 64 && first.cur_conf().ram_sz == cfg.ram_sz);
    assert(first.cur_conf().acpi_mode == acpi::full && first.cur_conf().nested && first.cur_conf().pt &&
           first.cur_conf().warm_rst);
    assert(!first.set_stor(static_cast<stor>(2)) && first.cur_conf().stor_mode == stor::virtio);
    assert(first.set_stor(stor::nvme) && first.cur_conf().stor_mode == stor::nvme);
    assert(first.setup() && first.ready() && !first.setup() && !first.faulted());
    assert(first.quiesce() && first.flush());
    assert(first.cur_conf().msr_bmp && first.cur_conf().high_ram && first.cur_conf().tsc_sync &&
           first.cur_conf().s5_menu);

    assert(second.conf({}) && !second.setup());  // RAM unconfigured.
    assert(!second.ready() && !second.faulted());
    assert(first.reap() && !first.ready() && !first.faulted());
    assert(first.cur_conf().vcpus == 1 && first.cur_conf().gen == 0 && !first.cur_conf().ram_sz &&
           first.cur_conf().stor_mode == stor::virtio);
    assert(!first.cur_conf().msr_bmp && !first.cur_conf().high_ram && !first.cur_conf().tsc_sync &&
           !first.cur_conf().s5_menu);
    assert(!second.setup() && second.reap());
    assert(first.conf({.ram_sz = 0x200000}) && first.setup() && first.reap());
}
