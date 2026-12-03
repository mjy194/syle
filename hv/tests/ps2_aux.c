#include "../../hvpp/vm/devices/ps2_aux.h"
#include <assert.h>
#include <stdio.h>
int main(void){
 struct ps2_controller_state a,b;
 ps2_controller_reset(&a);ps2_controller_reset(&b);
 ps2_aux_command(&a,0xf3,0);assert(a.parameter==0xf3&&a.aux[0]==0xfa);
 ps2_aux_command(&a,200,0);assert(!a.parameter&&a.rate==200&&b.rate==100);
 ps2_aux_command(&a,0xe8,0);ps2_aux_command(&a,3,0);assert(a.resolution==3);
 ps2_aux_command(&a,0xf4,0);ps2_aux_command(&a,0xf0,0);ps2_aux_command(&a,0xe7,0);
 assert(a.streaming&&a.remote&&a.scaled&&!b.streaming&&!b.remote&&!b.scaled);
 struct ps2_motion motion={7,-128,128};
 ps2_aux_command(&a,0xeb,&motion);
 assert(a.aux_count==4&&a.aux[0]==0xfa&&a.aux[1]==0x1f&&a.aux[2]==128&&a.aux[3]==128);
 ps2_aux_command(&a,0xe9,0);
 assert(a.aux_count==4&&a.aux[1]==0x77&&a.aux[2]==3&&a.aux[3]==200);
 ps2_aux_command(&a,0xeb,0);
 assert(a.aux[1]==15&&!a.aux[2]&&!a.aux[3]);
 ps2_aux_command(&b,0xff,0);
 assert(b.aux_count==3&&b.aux[0]==0xfa&&b.aux[1]==0xaa&&b.aux[2]==0);
 assert(a.remote&&a.rate==200);
 ps2_aux_command(&a,0xf6,0);assert(!a.remote&&!a.scaled&&!a.streaming&&a.rate==100&&a.resolution==2);
 ps2_aux_command(&a,0x01,0);assert(a.aux_count==1&&a.aux[0]==0xfe);
 puts("PS/2 AUX: independent devices, command parameters, remote packet boundaries, status and reset PASS");
}
