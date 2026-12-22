/* Host-side test using mocked GPIO, PL022 and TinyUSB interfaces.
 * Checks state transitions, not electrical characteristics. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define main firmware_main
#include "../main.c"
#undef main

static struct { uint mux; bool output, pull, level; } pins[30];
static bool peripheral_on, mounted=true, abort_on_write, button_busy, sense_high, sense_trip;
static uint32_t spi_reads, spi_writes, uart_services;
static uint8_t rx[32], tx[32];
static uint32_t rx_pos, rx_len, tx_len;
static spi_inst_t spi_instance;
spi_inst_t *spi1=&spi_instance;

void gpio_init(uint p) { pins[p].output=false; pins[p].mux=GPIO_FUNC_SIO; pins[p].level=false; }
void gpio_put(uint p, bool v) { pins[p].level=v; }
void gpio_set_dir(uint p, bool v) { pins[p].output=v; }
void gpio_set_function(uint p, uint v) { pins[p].mux=v; }
void gpio_set_drive_strength(uint p, uint v) { (void)p; (void)v; }
void gpio_pull_up(uint p) { pins[p].pull=true; }
void gpio_disable_pulls(uint p) { pins[p].pull=false; }
uint spi_init(spi_inst_t *s, uint b) { assert(s==spi1); assert(!peripheral_on); peripheral_on=true; return b; }
void spi_deinit(spi_inst_t *s) { assert(s==spi1); assert(peripheral_on); peripheral_on=false; }
uint spi_set_baudrate(spi_inst_t *s, uint b) { assert(s==spi1 && peripheral_on); return b; }
int spi_write_blocking(spi_inst_t *s,const uint8_t *p,uint32_t n) { assert(s==spi1 && peripheral_on && !pins[13].level); (void)p; spi_writes++; return n; }
int spi_read_blocking(spi_inst_t *s,uint8_t filler,uint8_t *p,uint32_t n) { assert(s==spi1 && peripheral_on && !pins[13].level); (void)filler; memset(p,0xab,n); spi_reads++; return n; }
uint32_t clock_get_hz(int c) { (void)c; return 125000000; }
void tud_task(void) { if (abort_on_write && spi_writes) { abort_on_write=false; tud_cdc_line_state_cb(0,false,false); } }
bool tud_mounted(void) { return mounted; }
bool tud_cdc_n_ready(uint8_t n) { assert(n==0); return mounted; }
uint32_t tud_cdc_n_available(uint8_t n) { assert(n==0); return rx_len-rx_pos; }
uint32_t tud_cdc_n_read(uint8_t n,void *p,uint32_t len) { assert(n==0); len=MIN(len,rx_len-rx_pos); memcpy(p,rx+rx_pos,len); rx_pos+=len; return len; }
uint32_t tud_cdc_n_write_available(uint8_t n) { assert(n==0); return sizeof(tx)-tx_len; }
uint32_t tud_cdc_n_write(uint8_t n,const void *p,uint32_t len) { assert(n==0 && tx_len+len<=sizeof(tx)); memcpy(tx+tx_len,p,len); tx_len+=len; return len; }
void tud_cdc_n_read_flush(uint8_t n) { assert(n==0); rx_pos=rx_len; }
void tud_cdc_n_write_clear(uint8_t n) { assert(n==0); tx_len=0; }
void tud_cdc_n_write_flush(uint8_t n) { assert(n==0); }
void tusb_init(void) {}
void uart_monitor_init(void) {}
void power_control_init(void) {}
void power_control_reset(void) { button_busy=false; }
bool power_control_busy(void) { return button_busy; }
void power_control_service(bool armed) { assert(!armed || !button_busy); }
void power_sense_init(void) {}
void power_sense_service(bool busy) { (void)busy; }
bool power_sense_high(void) { return sense_high; }
bool power_sense_ready(void) { return !sense_high && !sense_trip && !button_busy; }
void power_sense_trip(void) { sense_trip=true; }
void power_sense_clear_trip(void) { sense_trip=false; }
bool power_sense_tripped(void) { return sense_trip; }
void uart_monitor_service(void) { uart_services++; }
static void feed(const uint8_t *p,uint32_t n) { if(n) memcpy(rx,p,n); rx_len=n; rx_pos=tx_len=0; }
static void released(void) {
    assert(!spi_enabled && !peripheral_on);
    for(unsigned i=12;i<=15;i++) assert(!pins[i].output && !pins[i].pull && pins[i].mux==GPIO_FUNC_SIO);
    assert(pins[9].mux==2 && pins[9].pull);
}
static void armed(void) {
    assert(spi_enabled && peripheral_on && pins[13].output && pins[13].level);
    assert(pins[12].mux==GPIO_FUNC_SPI && pins[14].mux==GPIO_FUNC_SPI && pins[15].mux==GPIO_FUNC_SPI);
    assert(pins[9].mux==2 && pins[9].pull);
}
int main(void) {
    pins[9].mux=2; pins[9].pull=true;
    disable_spi(); released();
    assert(cmdmap[2]==3);
    tud_mount_cb();
    tud_cdc_line_state_cb(0,true,false);
    /* Explicit unfloat persists through manual command-port closure. */
    feed(NULL,0); s_cmd_spi_unfloat(); armed(); assert(tx_len==1 && tx[0]==S_ACK);
    tud_cdc_line_state_cb(0,false,false); armed();
    tud_cdc_line_state_cb(1,true,false);
    tud_cdc_line_state_cb(1,false,false); armed();
    feed(NULL,0); s_cmd_spi_float(); released(); assert(tx_len==1 && tx[0]==S_ACK);
    feed(NULL,0); s_cmd_spi_float(); released();
    /* SPI frequency query/change must not re-arm the bus. */
    uint32_t speed=16000000;
    feed((uint8_t*)&speed,4); s_cmd_s_spi_freq(); released(); assert(tx_len==5 && tx[0]==S_ACK);
    /* Interlock refuses both explicit and implicit rearm while button pressed. */
    const uint8_t blocked_op[]={1,0,0,2,0,0,0x9f};
    button_busy=true;
    feed(NULL,0); s_cmd_spi_unfloat(); released(); assert(tx_len==1 && tx[0]==S_NAK);
    feed(blocked_op,sizeof(blocked_op)); s_cmd_o_spiop(); released();
    assert(tx_len==1 && tx[0]==S_NAK && rx_pos==rx_len && !spi_reads && !spi_writes);
    const uint8_t enable=1;
    feed(&enable,1); s_cmd_s_pin_state(); released(); assert(tx_len==1 && tx[0]==S_NAK);
    button_busy=false;
    sense_high=true;
    feed(NULL,0); s_cmd_spi_unfloat(); released(); assert(tx_len==1 && tx[0]==S_NAK);
    feed(blocked_op,sizeof(blocked_op)); s_cmd_o_spiop(); released();
    assert(tx_len==1 && tx[0]==S_NAK && rx_pos==rx_len);
    sense_high=false;
    /* Next SPI transaction implicitly re-arms. */
    uint8_t op[]={1,0,0,2,0,0,0x9f};
    tud_cdc_line_state_cb(0,true,false);
    feed(op,sizeof(op)); s_cmd_o_spiop(); armed();
    assert(baud==speed && tx_len==3 && tx[0]==S_ACK && tx[1]==0xab && tx[2]==0xab);
    /* The rail rising during an armed session trips/aborts prior to more SPI. */
    sense_high=true;
    assert(!usb_service()); released(); assert(sense_trip && usb_abort_pending);
    usb_abort_pending=false; sense_high=false;
    feed(NULL,0); s_cmd_spi_unfloat(); released(); assert(tx_len==1 && tx[0]==S_NAK);
    feed(NULL,0); s_cmd_spi_float(); released(); assert(!sense_trip && tx[0]==S_ACK);
    feed(op,sizeof(op)); s_cmd_o_spiop(); armed();
    tud_cdc_line_state_cb(0,false,false); released(); assert(usb_abort_pending);
    usb_abort_pending=false;
    /* Abort after write: no additional accesses to deinitialized SPI. */
    tud_cdc_line_state_cb(0,true,false); spi_writes=spi_reads=0; abort_on_write=true;
    feed(op,sizeof(op)); s_cmd_o_spiop(); released();
    assert(spi_writes==1 && spi_reads==0 && usb_abort_pending);
    usb_abort_pending=false;
    const uint8_t on=1, off=0;
    feed(&on,1); s_cmd_s_pin_state(); armed();
    feed(&off,1); s_cmd_s_pin_state(); released();
    enable_spi(); armed(); tud_suspend_cb(false); released();
    usb_abort_pending=false; enable_spi(); armed(); tud_umount_cb(); released();
    assert(uart_services>0);
    puts("SPI float/unfloat, GPIO isolation, SPI rearm, abort, clock and UART isolation: PASS");
    return 0;
}
