/* Host mock validates behavior against the actual power_control.c implementation.
 * Does not validate RP2040 pad voltages, electrical levels or timing on hardware. */
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "../power_control.c"

static bool driven, latch, pull, no_alarm, ready=true, irq_disabled;
static unsigned pulse_count;
static alarm_id_t next_alarm=1, scheduled;
static alarm_callback_t callback;
static uint32_t duration;
static uint64_t clock_us;
static char in[1024], out[2048];
static size_t input_len, input_pos, output_len;
void gpio_init(uint pin) { assert(pin==10); driven=false; }
void gpio_put(uint pin,bool v) { assert(pin==10 && !v); latch=v; }
void gpio_set_dir(uint pin,bool output) { assert(pin==10 && (!output || (!latch && scheduled))); if(output) ++pulse_count; driven=output; }
void gpio_disable_pulls(uint pin) { assert(pin==10); pull=false; }
uint32_t save_and_disable_interrupts(void) { assert(!irq_disabled); irq_disabled=true; return 0; }
void restore_interrupts(uint32_t v) { assert(v==0 && irq_disabled); irq_disabled=false; }
alarm_id_t add_alarm_in_ms(uint32_t ms,alarm_callback_t cb,void *arg,bool past) {
    assert(!arg && !past && irq_disabled && ms>=100 && ms<=6000 && !scheduled);
    if(no_alarm) return -1;
    duration=ms; callback=cb; scheduled=next_alarm++; return scheduled;
}
bool cancel_alarm(alarm_id_t id) { assert(id==scheduled); scheduled=0; return true; }
uint64_t time_us_64(void) { return clock_us; }
bool tud_cdc_n_ready(uint8_t itf) { assert(itf==2); return ready; }
uint32_t tud_cdc_n_available(uint8_t itf) { assert(itf==2); return input_len-input_pos; }
uint32_t tud_cdc_n_read(uint8_t itf,void *buf,uint32_t n) {
    assert(itf==2); n=MIN(n,input_len-input_pos); memcpy(buf,in+input_pos,n); input_pos+=n; return n;
}
uint32_t tud_cdc_n_write_available(uint8_t itf) { assert(itf==2); return sizeof(out)-1-output_len; }
uint32_t tud_cdc_n_write(uint8_t itf,const void *buf,uint32_t n) {
    assert(itf==2 && n<=sizeof(out)-1-output_len); memcpy(out+output_len,buf,n); output_len+=n; out[output_len]=0; return n;
}
void tud_cdc_n_write_flush(uint8_t itf) { assert(itf==2); }
void tud_cdc_n_read_flush(uint8_t itf) { assert(itf==2); input_pos=input_len; }
void tud_cdc_n_write_clear(uint8_t itf) { assert(itf==2); output_len=0; out[0]=0; }
static void feed(const char *s,bool armed) {
    size_t n=strlen(s); assert(n<sizeof(in));
    memcpy(in,s,n); input_len=n; input_pos=0; output_len=0; out[0]=0;
    do { power_control_service(armed); } while(input_pos<input_len);
}
static void fire(void) {
    assert(driven && scheduled && callback);
    alarm_id_t id=scheduled; scheduled=0; clock_us+=duration*1000u;
    assert(!callback(id,NULL)); assert(!driven && !active);
    power_control_service(false);
}
#define ID "\"id\":\"abcdef0123456789\""
#define REQ(action) "{" ID ",\"action\":\"" action "\"}\n"
bool power_sense_high(void) { return false; }
bool power_sense_ready(void) { return !active; }
bool power_sense_tripped(void) { return false; }
int main(void) {
    pull=true; power_control_init(); assert(!driven && !latch && !pull);
    feed(REQ("status"),false); assert(strstr(out,"\"ok\":true") && strstr(out,"\"pressed\":false") && strstr(out,"abcdef0123456789"));
    feed(REQ("press"),false);
    assert(driven && active && scheduled && duration==200 && !output_len);
    fire(); assert(strstr(out,"\"ok\":true") && strstr(out,"\"ms\":200"));
    feed(REQ("hold"),false); assert(driven && duration==5000); fire();
    assert(strstr(out,"\"ms\":5000"));
    feed("{\"ms\":6000,\"action\":\"pulse\"," ID "}\r\n",false);
    assert(driven && duration==6000); fire(); assert(strstr(out,"\"ms\":6000"));
    feed("{" ID ",\"action\":\"pulse\",\"ms\":100}\n",false);
    assert(driven && duration==100); fire();
    unsigned prev=pulse_count;
    const char *bad[]={
        "{" ID ",\"action\":\"pulse\",\"ms\":99}\n",
        "{" ID ",\"action\":\"pulse\",\"ms\":6001}\n",
        "{" ID ",\"action\":\"pulse\",\"ms\":-100}\n",
        "{" ID ",\"action\":\"press\",\"ms\":200}\n",
        "{" ID ",\"action\":\"hold\",\"action\":\"press\"}\n",
        "{\"id\":\"bad\",\"action\":\"press\"}\n",
        "{" ID ",\"action\":\"press\"} extra\n",
        "{" ID ",\"action\":\"press\",\"extra\":0}\n"
    };
    for(size_t i=0;i<sizeof(bad)/sizeof(bad[0]);i++){
        feed(bad[i],false); assert(!driven && pulse_count==prev && strstr(out,"\"ok\":false"));
    }
    feed(REQ("press"),true); assert(!driven && pulse_count==prev && strstr(out,"float SPI"));
    no_alarm=true; feed(REQ("press"),false); assert(!driven && pulse_count==prev && strstr(out,"schedule"));
    no_alarm=false; feed(REQ("hold"),false); assert(driven);
    feed(REQ("release"),false); assert(!driven && !scheduled && strstr(out,"pulse cancelled") && strstr(out,"\"ok\":true"));
    feed(REQ("hold"),false); assert(driven);
    power_control_reset(); assert(!driven && !scheduled && !pending);
    power_control_service(false); assert(!output_len);
    /* Stale partial line cannot complete after idle interval. */
    feed("{" ID ",\"action\":",false); clock_us+=2000000;
    feed("\"press\"}\n",false); assert(!driven);
    feed(REQ("press"),false); assert(driven); fire();
    puts("PASS: GP10 never drives high, press/hold/pulse timings, malformed input, SPI interlock, cancellation, alarm failure, USB reset, partial timeout");
    return 0;
}
