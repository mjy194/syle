#include "guest.h"
#include "../../include/syle/host_console.h"
#include <stdbool.h>

static void print(const char *s) {
    unsigned n=0;
    while(s[n]) n++;
    syle_guest_call(1,(uintptr_t)s,n);
}

#ifdef SYLE_MULTI_VM
#include "firmware_multi.inc"
#else
#ifdef SYLE_RUNTIME_SMP
static unsigned select_vcpus(void) {
    unsigned count=0;
    bool invalid=false;
    print("M2 vCPUs (1-128)\n");
    for (;;) {
        int64_t key=syle_guest_call(SYLE_HOST_CONSOLE_RECV,0,0);
        if (key==SYLE_HOST_CONSOLE_EMPTY) continue;
        if (key=='\r'||key=='\n') return invalid?0:count;
        if (key<'0'||key>'9') {
            if (key<0) return 0;
            invalid=true;
        } else if (!invalid) {
            count=count*10+(unsigned)(key-'0');
            invalid=count>SYLE_GUEST_MAX_VCPUS;
        }
    }
}
#endif

void firmware_lifecycle_main(void) {
    int64_t handle=0;
    bool running=false, attached=false, failed=false, powered_off=false;
#ifdef SYLE_RUNTIME_SMP
    unsigned vcpus=0;
#endif
    const char *menu="\nM2 [c]reate "
#ifdef SYLE_NESTED_VMX
        "[n]ested create "
#endif
#ifdef SYLE_RUNTIME_SMP
        "[v]CPU count "
#endif
        "[s]tart/resume [p]ause [a]ttach [d]estroy [q]uit\n";
    bool no_uart=(syle_guest_call(SYLE_HOST_CONSOLE_RECV,0,0)==SYLE_HOST_CONSOLE_UNAVAILABLE);
#ifdef SYLE_AUTOSTART
    no_uart=true;
#endif
    if (no_uart) {
        print("[2/6] MGMT: Bare-metal auto-start (no host UART), creating Win11 VM...\n");
#ifdef SYLE_NESTED_VMX
        uint64_t profile=SYLE_GUEST_NESTED_BOOT_PROFILE;
#else
        uint64_t profile=SYLE_GUEST_BOOT_PROFILE;
#endif
        handle=syle_guest_call(SYLE_GUEST_CREATE,0,profile);
        if (handle<=0) {
            print("[ERROR] SYLE_GUEST_CREATE failed\n=== M2 BARE-METAL HALTED ON ERROR (see logs above) ===\n");
            for (;;) __asm__ volatile("pause");
        }
        else if (syle_guest_call(SYLE_GUEST_START,handle,0)) {
            print("[ERROR] SYLE_GUEST_START failed\n=== M2 BARE-METAL HALTED ON ERROR (see logs above) ===\n");
            for (;;) __asm__ volatile("pause");
        }
        else { running=true; print("[6/6] VMX: Guest started (waiting for OVMF/Windows display)...\n"); }
    } else {
        print(menu);
    }
    while (!failed) {
        if (running) {
            int64_t step=syle_guest_call(SYLE_GUEST_STEP,handle,0);
            if (step==SYLE_GUEST_POWERED_OFF) {
                running=false; attached=false; powered_off=true;
                print("\nSyle - Windows is powered off\n[1] Power on Windows (Enter or left-click)\n");
                continue;
            }
            if (step) { failed=true; break; }
            for (unsigned i=0;i<128;i++) {
                int64_t byte=syle_guest_call(SYLE_GUEST_CONSOLE_RECV,handle,0);
                if (byte==-SYLE_GUEST_EBUSY) break;
                if (byte<0 || byte>255 || syle_guest_call(1,(uintptr_t)&byte,1)!=1) { failed=true; break; }
            }
            if (failed) break;
            if (attached) {
                int64_t space=syle_guest_call(SYLE_GUEST_CONSOLE_SPACE,handle,0);
                if (space<0) {failed=true; break;}
                if (!space) continue;
            }
        }
        if (no_uart && !powered_off) continue;
        int64_t key=syle_guest_call(SYLE_HOST_CONSOLE_RECV,0,0);
        if (key==SYLE_HOST_CONSOLE_EMPTY) continue;
        if (key<0 || key>255) { failed=true; break; }
        if (powered_off) {
            if (key!='1' && key!='\r' && key!='\n' && key!='s') continue;
            if (syle_guest_call(SYLE_GUEST_START,handle,0)) {failed=true;break;}
            running=true; powered_off=false;
            print("M2 running\n");
        } else if (attached && key!=29) {
            if (syle_guest_call(SYLE_GUEST_CONSOLE_SEND,handle,key)) {failed=true;break;}
        } else if (attached) {
            attached=false;
            print(menu);
        } else if (!handle && (key=='c'
#ifdef SYLE_NESTED_VMX
                               || key=='n'
#endif
                               )) {
            uint64_t profile=key=='c'?SYLE_GUEST_BOOT_PROFILE:SYLE_GUEST_NESTED_BOOT_PROFILE;
#ifdef SYLE_RUNTIME_SMP
            profile|=(uint64_t)vcpus<<SYLE_GUEST_CREATE_VCPU_SHIFT;
#endif
            handle=syle_guest_call(SYLE_GUEST_CREATE,0,profile);
            if (handle<=0) {syle_guest_call(SYLE_GUEST_REAP,0,0);handle=0;failed=true;break;}
            print("M2 ready\n");
#ifdef SYLE_RUNTIME_SMP
        } else if (key=='v' && !handle) {
            unsigned count=select_vcpus();
            if (count) vcpus=count;
            print(count?"M2 vCPU count set\n":"M2 invalid vCPU count\n");
#endif
        } else if (key=='s' && handle && !running) {
            if (syle_guest_call(SYLE_GUEST_START,handle,0)) {failed=true;break;}
            running=true;
            print("M2 running\n");
        } else if (key=='p' && running) {
            if (syle_guest_call(SYLE_GUEST_STOP,handle,0)) {failed=true;break;}
            running=false;
            print("M2 paused\n");
        } else if (key=='a' && running) {
            attached=true;
            print("M2 attached (Ctrl-] for management)\n");
        } else if (key=='d' && handle) {
            if (syle_guest_call(SYLE_GUEST_DESTROY,handle,0)) {failed=true;break;}
            running=false;handle=0;
            print("M2 destroyed\n");
        } else if (key=='q') break;
        else if (key!='\r' && key!='\n') print(menu);
    }
    if (no_uart && failed) {
        print("\n=== M2 BARE-METAL HALTED ON ERROR (see logs above) ===\n");
        for (;;) __asm__ volatile("pause");
    }
    if (handle && syle_guest_call(SYLE_GUEST_DESTROY,handle,0)) failed=true;
    print(failed?"M2 failed\n":"M2 closed\n");
    syle_guest_call(3,failed,0);
    __builtin_trap();
}
#endif
