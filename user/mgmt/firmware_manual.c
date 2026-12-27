#include "guest.h"
#include "../../include/syle/host_console.h"
#include <stdbool.h>

static void print(const char *s) {
    unsigned n=0;
    while(s[n]) n++;
    syle_guest_call(1,(uintptr_t)s,n);
}

#include "firmware_multi.inc"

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

static void single_menu(bool runtime) {
    print("\nM2 [c]reate "
#ifdef SYLE_NESTED_VMX
          "[n]ested create "
#endif
    );
    if (runtime) print("[v]CPU count ");
    print("[s]tart/resume [p]ause [a]ttach [d]estroy [q]uit\n");
}

void firmware_lifecycle_main(void) {
    const int64_t info=syle_guest_call(SYLE_GUEST_RUNTIME_INFO,0,0);
    const unsigned menu=info<0 ? 0u : (unsigned)info & 0xffu;
    const unsigned slots=((unsigned)info >> 8) & 0xffu;
    if (menu==2 || menu==3) {
        if (slots<2 || slots>3 || (menu==2 && slots!=2)) {
            print("Invalid slots\n");
            syle_guest_call(3,1,0);
            __builtin_trap();
        }
        firmware_multi(menu==3, slots);
        __builtin_trap();
    }
    const bool runtime=menu==1;
    int64_t handle=0;
    bool running=false, attached=false, failed=false, powered_off=false;
    unsigned vcpus=0;
    bool no_uart=(syle_guest_call(SYLE_HOST_CONSOLE_RECV,0,0)==SYLE_HOST_CONSOLE_UNAVAILABLE);
#ifdef SYLE_AUTOSTART
    no_uart=true;
#endif
    if (no_uart) {
        print("[2/6] Auto-start\n");
#ifdef SYLE_NESTED_VMX
        uint64_t profile=SYLE_GUEST_NESTED_BOOT_PROFILE;
#else
        uint64_t profile=SYLE_GUEST_BOOT_PROFILE;
#endif
        handle=syle_guest_call(SYLE_GUEST_CREATE,0,profile);
        if (handle<=0) print("CREATE failed\n");
        else if (syle_guest_call(SYLE_GUEST_START,handle,0)) print("START failed\n");
        else { running=true; print("[6/6] Guest started\n"); }
        failed=!running;
    } else {
        single_menu(runtime);
    }
    while (!failed) {
        if (running) {
            int64_t step=syle_guest_call(SYLE_GUEST_STEP,handle,0);
            if (step==SYLE_GUEST_POWERED_OFF) {
                running=false; attached=false; powered_off=true;
                print("\nWindows is powered off\n[1] Power on (Enter or click)\n");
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
            single_menu(runtime);
        } else if (!handle && (key=='c'
#ifdef SYLE_NESTED_VMX
                               || key=='n'
#endif
                               )) {
            uint64_t profile=key=='c'?SYLE_GUEST_BOOT_PROFILE:SYLE_GUEST_NESTED_BOOT_PROFILE;
            profile|=(uint64_t)vcpus<<SYLE_GUEST_CREATE_VCPU_SHIFT;
            handle=syle_guest_call(SYLE_GUEST_CREATE,0,profile);
            if (handle<=0) {syle_guest_call(SYLE_GUEST_REAP,0,0);handle=0;failed=true;break;}
            print("M2 ready\n");
        } else if (runtime && key=='v' && !handle) {
            unsigned count=select_vcpus();
            if (count) vcpus=count;
            print(count?"M2 vCPU count set\n":"M2 invalid vCPU count\n");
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
        else if (key!='\r' && key!='\n') single_menu(runtime);
    }
    if (no_uart && failed) {
        print("M2 BARE-METAL HALTED ON ERROR\n");
        for (;;) __asm__ volatile("pause");
    }
    if (handle && syle_guest_call(SYLE_GUEST_DESTROY,handle,0)) failed=true;
    print(failed?"M2 failed\n":"M2 closed\n");
    syle_guest_call(3,failed,0);
    __builtin_trap();
}
