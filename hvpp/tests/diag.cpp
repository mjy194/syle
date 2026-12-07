#include "../support/diag.hpp"
#include "../mach/firmware_reports.h"

#include <cassert>
#include <cstring>

namespace d = syle::diag;
namespace {
char log_buffer[8192]{};
size_t used{};
uint64_t tick{123};
unsigned drains{},bytes{};
void log(const char *s){
    const auto n=std::strlen(s);
    assert(n<sizeof log_buffer-used);
    std::memcpy(log_buffer+used,s,n+1);
    used+=n;
}
void hex(uint64_t v){assert(v<=4096);log(v==16?"0x10":"[hex]");}
void drain(){++drains;}
void emit(uint8_t b){assert(b==42);++bytes;}
uint64_t tsc(){return tick;}
uint64_t generation(){return 7;}
uint64_t log_base(){return 0;}
const char *buffer(size_t *n){*n=used;return log_buffer;}
bool sample(uint64_t *v){*v=50000001;return true;}
void snapshot(syle_diag_watch_view *v){v->halted=true;v->pic_window=true;}
bool has(const char *s){return std::strstr(log_buffer,s)!=nullptr;}
unsigned occurrences(const char *s){unsigned n=0;for(const char *p=log_buffer;(p=std::strstr(p,s));p+=std::strlen(s))++n;return n;}
void clear(){used=0;log_buffer[0]=0;}
}
static unsigned raw_log_calls = 0;
extern "C" {
void log_text(const char *) { ++raw_log_calls; }
void log_hex(uint64_t) { ++raw_log_calls; }
void host_log_checkpoint(void) {}
bool fwm_read_ram(struct firmware_memory *, uint64_t, void *, size_t) { return false; }
}
static size_t fake_io_fetch(uint64_t, uint8_t bytes[15]) { bytes[0] = 0xec; return 1; }
int main(){
    bool first=false;
    syle_diag_poll_view view{};
    d::bind({},false);d::set_perf({},false);d::reset();d::begin_perf();
    d::on_stage("disabled");d::on_exit(first,"disabled",16);d::on_exit(SYLE_DIAG_FIRST_CPUID,16);
    d::on_irq(SYLE_DIAG_IRQ_QUEUE,"disabled",33,0,0,0);d::dump_fail();
    assert(!first&&!d::on_disp(view)&&!d::poll(view,snapshot)&&!used);
    d::bind({log,hex,drain},true);d::reset();
    assert(!d::ok()&&d::start()&&d::ok()&&d::defer());
    d::text("retained-");d::quiet(true);d::text("hidden");d::quiet(false);d::hex(16);
    d::console_byte(42,emit);assert(bytes==1&&d::console_count()==1&&d::console_data()[0]==42);
    assert(!used);
    d::finish();assert(!d::ok()&&drains==1&&has("retained-")&&!has("hidden")&&d::receipt().encoded);
    d::finish();assert(drains==2&&occurrences("guest_execution_stopped")==1);
    clear();d::reset();assert(d::start()&&d::defer());
    d::text("keep-unflushed");d::dump_fail();d::text("raw-after-failure");
    assert(has("unsafe_host_fatal_no_drain_guarantee")&&has("raw-after-failure")&&!has("keep-unflushed"));
    clear();d::on_exit(first,"first-exit",16);d::on_exit(first,"first-exit",16);
    d::on_exit(SYLE_DIAG_FIRST_CPUID,16);d::on_exit(SYLE_DIAG_FIRST_CPUID,16);
    assert(first&&occurrences("first-exit")==1&&occurrences("USER_CPUID")==1);
    syle_diag_perf_ops ops{};
    ops.tsc=tsc;ops.generation=generation;ops.log_base=log_base;ops.log_buffer=buffer;ops.sample=sample;
    d::set_perf(ops,true);d::begin_perf();
    d::on_stage("ready");assert(has("PERF.BOOT gen=7 tsc=123 stage=ready"));
    view.ref=1;view.display.frames=1;view.display.lit=50;view.display.pixels=100;
    assert(d::poll(view,snapshot)&&has("PERF.SCREEN")&&has("first_scanout")&&has("user_mode_exit"));
    d::on_irq(SYLE_DIAG_IRQ_PRIORITY,"clock_readback",0,0xd0,16,0);
    d::on_irq(SYLE_DIAG_IRQ_QUEUE,"timer",0xd1,0,0,0);d::on_irq(SYLE_DIAG_IRQ_HALT,nullptr,0,2,16,0);
    d::on_irq(SYLE_DIAG_IRQ_WAKE,nullptr,0xd1,0,16,0);assert(has("D1_WAKE"));
    view.ref+=10000000;view.display.lit=0;
    assert(!d::on_disp(view)&&has("event=black"));
    d::on_irq(SYLE_DIAG_IRQ_HALT,nullptr,0,2,16,0);
    assert(d::poll(view,snapshot)&&has("PERF.BSP_STALL")&&has("phase=halt"));
    const auto before=used;
    d::set_perf(ops,false);d::on_stage("ignore");d::on_irq(SYLE_DIAG_IRQ_EVENT,"ignore",1,0,0,0);
    assert(!d::on_disp(view)&&!d::poll(view,snapshot)&&used==before);
    clear();raw_log_calls=0;d::reset();d::quiet(false);assert(d::start()&&d::defer());
    syle_report_io_instruction_diag(0x1234,fake_io_fetch);
    assert(raw_log_calls==0&&used==0);
    d::finish();
    assert(raw_log_calls==0&&has("OVMF.CLOCK_APIC io_bytes rip=")&&has("available=")&&has("byte="));
    clear();d::reset();d::quiet(true);
    syle_report_io_instruction_diag(0x1234,fake_io_fetch);
    assert(raw_log_calls==0&&used==0);
    clear();raw_log_calls=0;d::reset();d::quiet(false);assert(d::start()&&d::defer());
    syle_apic_id_diag_view av{};
    av.rip=0x20;av.io_fetch=fake_io_fetch;av.decoded=true;av.walk.valid=true;av.walk.count=1;
    av.walk.entry_gpa[0]=0x30;av.walk.entry_value[0]=0x7;
    syle_report_apic_id_diag(&av);
    syle_irq_lvt_diag_view lv{};
    lv.rip=0x24;lv.io_fetch=fake_io_fetch;lv.decoded=true;lv.walk.valid=true;lv.walk.count=1;
    lv.active_attempt=9;lv.walk.entry_gpa[0]=0x40;lv.walk.entry_value[0]=0x5;
    syle_report_irq_lvt_diag(&lv);
    assert(raw_log_calls==0&&used==0);
    d::finish();
    assert(raw_log_calls==0&&has("APIC_ID_diag")&&has("APIC_ID_walk")&&has("APIC_ID_PTE")&&
           has("LVT_same_diag")&&has("LVT_gpr")&&has("LVT_live")&&has("active_attempt=0x0000000000000009")&&has("LVT_walk")&&has("LVT_PTE"));
    raw_log_calls=0;
    syle_report_disk_failed(nullptr,1,2,nullptr,nullptr);
    syle_report_create_failed(3);
    syle_report_create_complete(1,2,3,4);
    syle_report_smp_clock(5,6);
    syle_report_gfx_release(1,2,3,4,5,6,true);
    uint64_t dbg_gpr[15]{};
    syle_report_debug_pf_snapshot(0,0x1000,2,dbg_gpr,nullptr);
    syle_report_debug_failed_step(42,30,true,nullptr);
    syle_report_debug_trace_cr0(0,false,28,0,1,2,3,nullptr);
    syle_report_debug_nested_exit(0,31,0,0x1a0,nullptr);
    assert(raw_log_calls>0);
    return 0;
}
