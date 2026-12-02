#include "../platform/control.h"
#include <assert.h>
#include <stdio.h>
struct context { unsigned calls, fail_at, reenter_at; struct firmware_platform_control *state; };
static bool step(struct context *c,unsigned stage) {
    assert(c->calls + 1 == stage); c->calls++;
    if (c->reenter_at == stage) assert(!platform_control_available(c->state));
    return c->fail_at != stage;
}
static bool drain(void *p) { return step(p,1); }
static bool flush(void *p) { return step(p,2); }
static bool retire(void *p) { return step(p,3); }
int main(void) {
    struct firmware_platform_control state = {0};
    struct context c = {.state=&state};
    struct platform_control_ops ops = {&c,drain,flush,retire};
    /* Bad ports/values or missing callbacks have no external side effects. */
    uint64_t value=2;
    assert(!platform_control_io(&state,0xcfb,false,&value,&ops));
    assert(!platform_control_io(&state,0x64,false,&value,&ops));
    assert(!platform_control_io(&state,0xcf8,false,&value,&ops));
    value=6;
    ops.flush=0;assert(!platform_control_io(&state,0xcf9,false,&value,&ops));
    assert(!c.calls&&!state.failed&&!state.busy&&!state.cf9);
    ops.flush=flush;
    for (unsigned stage=1;stage<=3;stage++) for (unsigned reentry=0;reentry<2;reentry++) {
        state=(struct firmware_platform_control){.cf9=2};
        c=(struct context){.state=&state,.fail_at=reentry?0:stage,.reenter_at=reentry?stage:0};
        value=0xab06;
        assert(!platform_control_io(&state,0xcf9,false,&value,&ops));
        assert(c.calls==stage&&value==0xab06&&state.cf9==2&&!state.reboot);
        assert(state.failed&&!state.busy);
        assert(!platform_control_io(&state,0xcf9,false,&value,&ops)&&c.calls==stage);
    }
    state=(struct firmware_platform_control){0};
    c=(struct context){.state=&state};value=6;
    assert(platform_control_io(&state,0xcf9,false,&value,&ops));
    assert(c.calls==3&&state.reboot&&state.cf9==6&&!state.failed&&!state.busy);
    /* Reading a reset port never invokes drain/flush, even with reboot set. */
    c.calls=2;value=0xab00;
    assert(platform_control_io(&state,0xcf9,true,&value,&ops)&&value==0xab06);
    assert(c.calls==3&&state.reboot);
    puts("platform control model: isolated header, admission, effect order, failure/reentry and publication PASS");
}
