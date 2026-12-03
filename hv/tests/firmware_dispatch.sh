#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$root" "$tmp" <<'PY'
from pathlib import Path
import sys
root, tmp = map(Path, sys.argv[1:])
ap = (root/'hv/firmware_ap_start.inc').read_text()
timer_start = ap.index('static bool firmware_ap_timer_exit')
timer = ap[timer_start:ap.index('\n}', timer_start)+3]
ap = ap[ap.index('static enum vm_exit_action firmware_ap_dispatch_cb'):ap.index('struct firmware_ap_continuation')]
bsp = (root/'hv/runtime/firmware.c').read_text()
entry = bsp[bsp.index('static bool dispatch(uint64_t reason){'):bsp.index('static uint64_t fmg_observed,fmg_reason;')]
bsp = (bsp[bsp.index('#ifdef SYLE_M2_DUAL_VCPU\n#define SYLE_AP_ROUTE'):bsp.index('static enum vm_exit_action firmware_halt_cb')] + bsp[bsp.index('static enum vm_exit_action firmware_cpuid_cb'):bsp.index('static enum vm_exit_action firmware_cr_cb')])
(tmp/'test.c').write_text('''
#include <assert.h>
#include <stdio.h>
#include "hvpp/vm/exit_dispatch.h"
#include "hvpp/hv/cpu_exit.h"
#define SYLE_M2_DUAL_VCPU 1
#define FW_CPU_COUNT 3
struct ap { unsigned entries; uint64_t last_reason; struct { struct { unsigned resume; } native; struct vm_exit_info exit; } execution; };
struct firmware_vm { struct {struct vm_exit_info exit;} bsp; struct ap aps[2]; unsigned selected_ap; uintptr_t vm_handle; } firmware_vm;
#define firmware_ap firmware_vm.aps[firmware_vm.selected_ap-1]
static unsigned ap_calls,bsp_calls,failures,timers;
static struct {struct {struct {struct {unsigned timer_shift;} caps;} host;} bsp;} host_pool;
static bool wr(unsigned field,uint64_t value){assert(field==0x482e&&value==(UINT64_C(1)<<(28-host_pool.bsp.host.caps.timer_shift)));timers++;return true;}
static bool reject_router,fail_handler;
static bool firmware_ap_cpuid_route(const char **step) { ++ap_calls; *step="injected"; return !fail_handler; }
static bool firmware_ap_failure(const char *step,bool entered) { assert(step&&entered); ++failures; return false; }
struct firmware_exit_frame {unsigned reason;};
static bool firmware_exit_admit(unsigned reason,struct firmware_exit_frame *out,bool *handled){out->reason=reason;*handled=false;return true;}
static bool firmware_cpuid_exit(const struct firmware_exit_frame *f){assert(f->reason==10);++bsp_calls;return true;}
static bool firmware_timer_exit(const struct firmware_exit_frame *f){assert(f->reason==52);return true;}
static enum vm_exit_action syle_vm_ctx_dispatch_exit(uintptr_t,const struct vm_exit_info *);
''' + timer + '\nstatic bool firmware_ap_timer_route(const char **step){(void)step;return firmware_ap_timer_exit();}\n' + ap + bsp + entry + '''
static enum vm_exit_action syle_vm_ctx_dispatch_exit(uintptr_t handle,const struct vm_exit_info *info) {
 assert(handle==17 && info->owner_cpu==0);
 if(reject_router)return VM_EXIT_FAULT;
 const struct vm_exit_handlers handlers={.ctx=&firmware_vm,.on_cpuid=firmware_cpuid_cb,.on_preemption_timer=firmware_timer_cb};
 return syle_vm_dispatch_exit(&handlers,info);
}
int main(void) {
 firmware_vm.vm_handle=17; firmware_vm.selected_ap=2; firmware_ap.last_reason=10;
 firmware_ap.execution.exit=(struct vm_exit_info){.cpu_id=2,.reason=10,.valid=CPU_EXIT_BASIC,.owner_cpu=7};
 assert(firmware_ap_dispatch_entry() && ap_calls==1 && !bsp_calls);
 assert(firmware_ap.entries==1 && firmware_ap.execution.native.resume==1);
 firmware_ap.last_reason=52;firmware_ap.execution.exit.reason=52;assert(firmware_ap_dispatch_entry()&&timers==1&&ap_calls==1);firmware_ap.last_reason=10;firmware_ap.execution.exit.reason=10;
 struct vm_exit_info info={.cpu_id=1,.reason=10,.owner_cpu=0};
 assert(firmware_cpuid_cb(&firmware_vm,&info)==VM_EXIT_FAULT && ap_calls==1);
 info.cpu_id=2; info.reason=12;
 assert(firmware_cpuid_cb(&firmware_vm,&info)==VM_EXIT_FAULT && ap_calls==1);
 info.reason=10;
 assert(firmware_cpuid_cb(0,&info)==VM_EXIT_FAULT && ap_calls==1);
 info.cpu_id=0;
 assert(firmware_cpuid_cb(&firmware_vm,&info)==VM_EXIT_CONTINUE && bsp_calls==1);
 firmware_vm.bsp.exit=(struct vm_exit_info){.cpu_id=0,.reason=10,.valid=CPU_EXIT_BASIC,.rip=0x1234,.vmcs=0x9000,.owner_cpu=7};
 assert(dispatch(10)&&bsp_calls==2);
 assert(!dispatch(12)&&bsp_calls==2);
 firmware_vm.bsp.exit.valid=0;assert(!dispatch(10)&&bsp_calls==2);
 firmware_ap.execution.exit.reason=12;
 assert(!firmware_ap_dispatch_entry()&&ap_calls==1&&failures==1);
 firmware_ap.execution.exit.reason=10;
 reject_router=true;
 assert(!firmware_ap_dispatch_entry() && ap_calls==1 && failures==2);
 reject_router=false; fail_handler=true;
 assert(!firmware_ap_dispatch_entry() && ap_calls==2 && failures>=2);
 puts("firmware dispatcher: BSP/AP routing, coordinator identity and rejection PASS");
}
''')
PY
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I"$root" -c "$tmp/test.c" -o "$tmp/test.o"
c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
    "$root/hvpp/vm/exit_dispatch.cpp" "$tmp/test.o" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
