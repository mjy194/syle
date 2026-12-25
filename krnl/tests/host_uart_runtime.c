#include "../io/host_uart_input.h"
#include <assert.h>
#include <stdio.h>
static uint8_t status,byte;static unsigned reads,data_reads;
static uint8_t read8(void *ctx,uint16_t port){(void)ctx;reads++;if(port==0x3fd)return status;assert(port==0x3f8);data_reads++;return byte;}
static bool uart_present;
static int host_console_recv(void){return host_uart_poll(uart_present,NULL,read8);}
int main(void){
 uart_present=0;assert(host_console_recv()==-2&&!reads);
 uart_present=1;status=0x60;assert(host_console_recv()==-1&&reads==1&&!data_reads);
 status=0x61;byte=0x1d;assert(host_console_recv()==0x1d&&data_reads==1);
 status=0x63;assert(host_console_recv()==-3&&data_reads==1);
 status=0xff;assert(host_console_recv()==-2&&data_reads==1);
 puts("host UART exact runtime integration PASS (mock registers)");
}
