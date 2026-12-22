#include <assert.h>
#include <stdio.h>
#include "../power_sense.c"
static bool high, busy, pull, input;
static uint64_t now;
void gpio_init(uint p) { assert(p==11); }
void gpio_set_dir(uint p,bool out) { assert(p==11 && !out); input=true; }
void gpio_pull_up(uint p) { assert(p==11); pull=true; }
bool gpio_get(uint p) { assert(p==11); return high; }
uint64_t time_us_64(void) { return now; }
bool power_control_busy(void) { return busy; }
int main(void) {
    high=true;
    power_sense_init(); assert(input && pull && !power_sense_ready());
    power_sense_service(false); now=10000000; assert(!power_sense_ready());
    high=false; power_sense_service(false); assert(!power_sense_ready());
    now+=1999999; assert(!power_sense_ready());
    now++; assert(power_sense_ready());
    high=true; assert(!power_sense_ready()); power_sense_service(false);
    high=false; power_sense_service(false); assert(!power_sense_ready());
    now+=2000000; assert(power_sense_ready());
    busy=true; power_sense_service(true); assert(!power_sense_ready());
    now+=6000000; busy=false; power_sense_service(false);
    assert(!power_sense_ready()); now+=2000000; assert(power_sense_ready());
    power_sense_trip(); now+=2000000; power_sense_service(false);
    now+=2000000; assert(power_sense_tripped() && !power_sense_ready());
    power_sense_clear_trip(); power_sense_service(false); assert(!power_sense_ready());
    now+=2000000; assert(power_sense_ready());
    puts("PASS: GP11 input/pull-up; high blocks; low settles for 2 seconds; power pulse resets settling; trips latch until explicit float");
    return 0;
}
