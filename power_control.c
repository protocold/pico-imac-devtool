/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "pico/stdlib.h"
#include "hardware/sync.h"
#include "tusb.h"
#include "power_control.h"
#include "power_sense.h"
#include <stdio.h>
#include <string.h>

#define PRESS_MS 200u
#define HOLD_MS 5000u
#define PULSE_MIN_MS 100u
#define PULSE_MAX_MS 6000u
#define LINE_LIMIT 256u
#define ID_LEN 16u
#define SERIAL_CHUNK 128u
#define PARTIAL_TIMEOUT_US 1000000u

/* Only used on core 0. The hardware alarm releases GP10 even if the
 * foreground is stalled. Never drive this pin high. */
static volatile bool active;
static volatile alarm_id_t alarm_id;
static bool pending;
static char pending_id[ID_LEN+1];
static unsigned pending_ms;
static char line[LINE_LIMIT];
static size_t line_len;
static bool discard_line;
static bool reset_pending;
static uint64_t last_byte_us;
static char tx[768];
static size_t txlen;

static int64_t end_pulse(alarm_id_t id, void *user_data) {
    (void)user_data;
    if (id == alarm_id) {
        gpio_set_dir(POWER_CONTROL_GPIO, GPIO_IN);
        active = false;
        alarm_id = 0;
    }
    return 0;
}

static void release_button(void) {
    uint32_t irq = save_and_disable_interrupts();
    alarm_id_t old = alarm_id;
    gpio_set_dir(POWER_CONTROL_GPIO, GPIO_IN);
    active = false;
    alarm_id = 0;
    restore_interrupts(irq);
    if (old > 0) cancel_alarm(old);
}

static bool start_pulse(unsigned ms) {
    if (ms < PULSE_MIN_MS || ms > PULSE_MAX_MS || active) return false;
    uint32_t irq = save_and_disable_interrupts();
    /* Schedule the release before ever asserting the pin. If no alarm is
     * available, fail closed. Minimum pulse duration is 100 ms. */
    alarm_id_t id = add_alarm_in_ms(ms, end_pulse, NULL, false);
    if (id <= 0) {
        restore_interrupts(irq);
        return false;
    }
    alarm_id = id;
    gpio_put(POWER_CONTROL_GPIO, 0);
    gpio_set_dir(POWER_CONTROL_GPIO, GPIO_OUT);
    active = true;
    restore_interrupts(irq);
    return true;
}

void power_control_init(void) {
    gpio_init(POWER_CONTROL_GPIO);
    gpio_set_dir(POWER_CONTROL_GPIO, GPIO_IN);
    gpio_put(POWER_CONTROL_GPIO, 0);
    gpio_disable_pulls(POWER_CONTROL_GPIO);
}

void power_control_reset(void) {
    release_button();
    pending = false;
    line_len = 0;
    discard_line = false;
    txlen = 0;
    reset_pending = true;
}

bool power_control_busy(void) { return active; }

/* Strict bounded subset of JSON: exactly id and action, optionally ms.
 * The host script uses fixed hex IDs and simple ASCII action strings. Reject
 * duplicate, unexpected, escaped, malformed or oversized fields. */
typedef struct {
    char id[ID_LEN+1];
    char action[12];
    unsigned ms;
    bool has_ms;
} request_t;

static void ws(const char **p) {
    while (**p == ' ' || **p == '\t' || **p == '\r' || **p == '\n') ++*p;
}
static bool quoted(const char **p, char *out, size_t size) {
    ws(p);
    if (*(*p)++ != '"') return false;
    size_t n=0;
    while (**p && **p!='"') {
        unsigned char c=(unsigned char)**p;
        if (c<32 || c>=127 || c=='\\' || n+1>=size) return false;
        out[n++]=*(*p)++;
    }
    if (**p!='"') return false;
    ++*p;
    out[n]=0;
    return true;
}
static bool number(const char **p, unsigned *out) {
    ws(p);
    if (**p<'0' || **p>'9') return false;
    if (**p=='0' && (*p)[1]>='0' && (*p)[1]<='9') return false;
    unsigned n=0;
    do {
        n=n*10u+(unsigned)(*(*p)++-'0');
        if (n>PULSE_MAX_MS) return false;
    } while (**p>='0' && **p<='9');
    *out=n;
    return true;
}
static bool valid_id(const char *s) {
    if (strlen(s)!=ID_LEN) return false;
    for (size_t i=0;i<ID_LEN;i++) {
        char c=s[i];
        if (!((c>='0' && c<='9') || (c>='a' && c<='f') ||
              (c>='A' && c<='F'))) return false;
    }
    return true;
}
static bool parse_request(const char *p, request_t *r) {
    memset(r,0,sizeof(*r));
    bool seen_id=false, seen_action=false;
    ws(&p);
    if (*p++!='{') return false;
    for (;;) {
        char key[12];
        if (!quoted(&p,key,sizeof(key))) return false;
        ws(&p);
        if (*p++!=':') return false;
        if (!strcmp(key,"id")) {
            if (seen_id || !quoted(&p,r->id,sizeof(r->id)) || !valid_id(r->id)) return false;
            seen_id=true;
        } else if (!strcmp(key,"action")) {
            if (seen_action || !quoted(&p,r->action,sizeof(r->action))) return false;
            seen_action=true;
        } else if (!strcmp(key,"ms")) {
            if (r->has_ms || !number(&p,&r->ms)) return false;
            r->has_ms=true;
        } else return false;
        ws(&p);
        char delimiter=*p++;
        if (delimiter=='}') break;
        if (delimiter!=',') return false;
    }
    ws(&p);
    return !*p && seen_id && seen_action;
}

static void reply(const char *id, bool ok, bool spi_armed, unsigned ms, const char *error) {
    /* ID is echoed only if valid hex; no user strings are interpolated. */
    char id_json[ID_LEN+3]="null";
    if (valid_id(id)) snprintf(id_json,sizeof(id_json),"\"%s\"",id);
    char buf[320];
    int n=snprintf(buf,sizeof(buf),
        "{\"id\":%s,\"ok\":%s,\"pressed\":%s,\"state\":\"%s\",\"spi_armed\":%s,\"sense_high\":%s,\"spi_safe\":%s,\"interlock_tripped\":%s,\"ms\":%u%s%s%s}\n",
        id_json,ok?"true":"false",active?"true":"false",active?"pressed":"released",
        spi_armed?"true":"false", power_sense_high()?"true":"false",
        power_sense_ready()?"true":"false",power_sense_tripped()?"true":"false",ms,error?",\"error\":\"":"",error?error:"",error?"\"":"");
    if (n>0 && (size_t)n<sizeof(buf) && (size_t)n<=sizeof(tx)-txlen) {
        memcpy(tx+txlen,buf,(size_t)n);
        txlen+=(size_t)n;
    }
}

static void finish_pending(bool ok, bool spi_armed) {
    if (!pending) return;
    reply(pending_id,ok,spi_armed,pending_ms,ok?NULL:"pulse cancelled");
    pending=false;
}

static void handle_line(bool spi_armed) {
    request_t r;
    if (!parse_request(line,&r)) {
        reply(r.id,false,spi_armed,0,"invalid request");
        return;
    }
    if (!strcmp(r.action,"status") && !r.has_ms) {
        reply(r.id,true,spi_armed,0,NULL);
        return;
    }
    if (!strcmp(r.action,"release") && !r.has_ms) {
        bool completed=!active;
        release_button();
        finish_pending(completed,spi_armed);
        reply(r.id,true,spi_armed,0,NULL);
        return;
    }
    unsigned ms=0;
    if (!strcmp(r.action,"press") && !r.has_ms) ms=PRESS_MS;
    else if (!strcmp(r.action,"hold") && !r.has_ms) ms=HOLD_MS;
    else if (!strcmp(r.action,"pulse") && r.has_ms &&
             r.ms>=PULSE_MIN_MS && r.ms<=PULSE_MAX_MS) ms=r.ms;
    else {
        reply(r.id,false,spi_armed,0,"invalid action or duration");
        return;
    }
    if (spi_armed || active || pending) {
        reply(r.id,false,spi_armed,0,spi_armed?"float SPI before power control":"pulse already in progress");
        return;
    }
    if (!start_pulse(ms)) {
        reply(r.id,false,spi_armed,0,"could not schedule pulse");
        return;
    }
    memcpy(pending_id,r.id,sizeof(pending_id));
    pending_ms=ms;
    pending=true;
}

static void drain_tx(void) {
    if (txlen) {
        uint32_t avail=tud_cdc_n_write_available(POWER_CONTROL_CDC);
        if (avail) {
            uint32_t n=tud_cdc_n_write(POWER_CONTROL_CDC,tx,MIN(txlen,avail));
            memmove(tx,tx+n,txlen-n);
            txlen-=n;
        }
    }
    tud_cdc_n_write_flush(POWER_CONTROL_CDC);
}

void power_control_service(bool spi_armed) {
    /* The original Python script intentionally sets DTR and RTS false.
     * Don't use tud_cdc_n_connected(), which checks DTR. */
    if (!tud_cdc_n_ready(POWER_CONTROL_CDC)) return;
    if (reset_pending) {
        tud_cdc_n_read_flush(POWER_CONTROL_CDC);
        tud_cdc_n_write_clear(POWER_CONTROL_CDC);
        reset_pending=false;
    }
    drain_tx();
    if (!active && pending && sizeof(tx)-txlen>=320)
        finish_pending(true,spi_armed);
    uint64_t now=time_us_64();
    if ((line_len || discard_line) && now-last_byte_us>PARTIAL_TIMEOUT_US) {
        line_len=0;
        discard_line=false;
    }
    /* Reserve room for two responses (release can cancel another request).
     * Work in bounded chunks to avoid starving serprog and the UART monitor. */
    for (unsigned i=0;i<SERIAL_CHUNK && sizeof(tx)-txlen>=640 &&
         tud_cdc_n_available(POWER_CONTROL_CDC);i++) {
        char ch;
        if (tud_cdc_n_read(POWER_CONTROL_CDC,&ch,1)!=1) break;
        last_byte_us=now;
        if (ch=='\n') {
            if (!discard_line && line_len) {
                line[line_len]=0;
                handle_line(spi_armed);
            }
            line_len=0;
            discard_line=false;
        } else if (!discard_line) {
            if (ch==0 || line_len>=sizeof(line)-1) discard_line=true;
            else line[line_len++]=ch;
        }
    }
    drain_tx();
}
