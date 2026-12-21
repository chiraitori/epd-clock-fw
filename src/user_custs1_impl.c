/**
 ****************************************************************************************
 *
 * @file user_custs1_impl.c
 *
 * @brief Peripheral project Custom1 Server implementation source code.
 *
 * Copyright (C) 2015-2023 Renesas Electronics Corporation and/or its affiliates.
 * All rights reserved. Confidential Information.
 *
 * This software ("Software") is supplied by Renesas Electronics Corporation and/or its
 * affiliates ("Renesas"). Renesas grants you a personal, non-exclusive, non-transferable,
 * revocable, non-sub-licensable right and license to use the Software, solely if used in
 * or together with Renesas products. You may make copies of this Software, provided this
 * copyright notice and disclaimer ("Notice") is included in all such copies. Renesas
 * reserves the right to change or discontinue the Software at any time without notice.
 *
 * THE SOFTWARE IS PROVIDED "AS IS". RENESAS DISCLAIMS ALL WARRANTIES OF ANY KIND,
 * WHETHER EXPRESS, IMPLIED, OR STATUTORY, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
 * OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT. TO THE
 * MAXIMUM EXTENT PERMITTED UNDER LAW, IN NO EVENT SHALL RENESAS BE LIABLE FOR ANY DIRECT,
 * INDIRECT, SPECIAL, INCIDENTAL OR CONSEQUENTIAL DAMAGES ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE, EVEN IF RENESAS HAS BEEN ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGES. USE OF THIS SOFTWARE MAY BE SUBJECT TO TERMS AND CONDITIONS CONTAINED IN
 * AN ADDITIONAL AGREEMENT BETWEEN YOU AND RENESAS. IN CASE OF CONFLICT BETWEEN THE TERMS
 * OF THIS NOTICE AND ANY SUCH ADDITIONAL LICENSE AGREEMENT, THE TERMS OF THE AGREEMENT
 * SHALL TAKE PRECEDENCE. BY CONTINUING TO USE THIS SOFTWARE, YOU AGREE TO THE TERMS OF
 * THIS NOTICE.IF YOU DO NOT AGREE TO THESE TERMS, YOU ARE NOT PERMITTED TO USE THIS
 * SOFTWARE.
 *
 ****************************************************************************************
 */

/*
 * INCLUDE FILES
 ****************************************************************************************
 */

#include "gpio.h"
#include "app_api.h"
#include "app.h"
#include "prf_utils.h"
#include "custs1.h"
#include "custs1_task.h"
#include "user_custs1_def.h"
#include "user_custs1_impl.h"
#include "user_peripheral.h"
#include "user_periph_setup.h"
#include "adc.h"

#include "epd.h"
#include <stdarg.h>

#undef sprintf
#define sprintf mini_sprintf

/*
 * GLOBAL VARIABLES
 ****************************************************************************************
 */

ke_msg_id_t timer_used      __SECTION_ZERO("retention_mem_area0"); //@RETENTION MEMORY
uint16_t indication_counter __SECTION_ZERO("retention_mem_area0"); //@RETENTION MEMORY
uint16_t non_db_val_counter __SECTION_ZERO("retention_mem_area0"); //@RETENTION MEMORY
int adcval;
int batt_mv = 3000;
int batt_pct = 100;

static uint8_t h24_format = 1;
static int tempreture = 25;

extern int adv_state;
extern int app_connection_idx;
extern char *bt_id;

/*
 * FUNCTION DECLARATIONS
 ****************************************************************************************
 */

static uint8_t batt_cal(uint16_t adc_sample);
static int day_serial(int y, int m, int d);
int clock_quiet(void);


int mini_sprintf(char *buf, const char *fmt, ...)
{
    char *p = buf;
    va_list ap;
    va_start(ap, fmt);

    while(*fmt){
        if(*fmt != '%'){
            *p++ = *fmt++;
            continue;
        }
        fmt++;
        if(!*fmt)
            break;
        if(*fmt == '%'){
            *p++ = '%';
            fmt++;
            continue;
        }
        int plus = 0, width = 0;
        char pad = ' ';
        if(*fmt == '+'){
            plus = 1;
            fmt++;
        }
        if(*fmt == '0'){
            pad = '0';
            fmt++;
        }
        while(*fmt >= '0' && *fmt <= '9')
            width = width * 10 + (*fmt++ - '0');
        if(!*fmt)
            break;

        char spec = *fmt++;
        if(spec == 's'){
            const char *s = va_arg(ap, const char *);
            if(!s) s = "";
            while(*s)
                *p++ = *s++;
        }else if(spec == 'd' || spec == 'x'){
            char tmp[12];
            int n = 0;
            unsigned int u;
            char sign = 0;
            if(spec == 'd'){
                int v = va_arg(ap, int);
                if(v < 0){
                    sign = '-';
                    u = 0u - (unsigned int)v;
                }else{
                    if(plus) sign = '+';
                    u = (unsigned int)v;
                }
            }else{
                u = va_arg(ap, unsigned int);
            }
            unsigned int base = (spec == 'x') ? 16u : 10u;
            do{
                unsigned int r = u % base;
                tmp[n++] = (char)(r < 10 ? ('0' + r) : ('a' + r - 10));
                u /= base;
            }while(u);

            int total = n + (sign ? 1 : 0);
            if(sign && pad == '0'){
                *p++ = sign;
                sign = 0;
            }
            while(total < width){
                *p++ = pad;
                total++;
            }
            if(sign)
                *p++ = sign;
            while(n > 0)
                *p++ = tmp[--n];
        }
    }
    *p = 0;
    va_end(ap);
    return (int)(p - buf);
}


/**
 * @brief Update the battery voltage, the battery percentage and notify it over BLE.
 */
int adc1_update(void)
{
    adc_offset_calibrate(ADC_INPUT_MODE_SINGLE_ENDED);
    adcval = adc_get_vbat_sample(false);
    int volt = (adcval*225)>>7;
    if(volt>0)
        batt_mv = volt;

    struct custs1_val_set_req *req = KE_MSG_ALLOC_DYN(CUSTS1_VAL_SET_REQ,
                                                      prf_get_task_from_id(TASK_ID_CUSTS1),
                                                      TASK_APP,
                                                      custs1_val_set_req,
                                                      DEF_SVC1_ADC_VAL_1_CHAR_LEN);
    req->conidx = app_env->conidx;
    req->handle = SVC1_IDX_ADC_VAL_1_VAL;
    req->length = DEF_SVC1_ADC_VAL_1_CHAR_LEN;
    req->value[0] = volt&0xff;
    req->value[1] = volt>>8;
    KE_MSG_SEND(req);

    batt_pct = batt_cal(adcval);
    return volt;
}


/****************************************************************************************/

/**
 * Lunar year table (2020-2051).
 * High nibble: leap month (0 = none), low 12 bits: big/small month flags.
 */
static const uint16_t lunar_year_info[32] =
{
    0x07954, 0x06aa0, 0x0ad50, 0x05b52, 0x04b60, 0x0a6e6, 0x0a4e0, 0x0d260, 0x0ea65, 0x0d530, //2020-2029
    0x05aa0, 0x076a3, 0x096d0, 0x04afb, 0x04ad0, 0x0a4d0, 0x0d0b6, 0x0d250, 0x0d520, 0x0dd45, //2030-2039
    0x0b5a0, 0x056d0, 0x055b2, 0x049b0, 0x0a577, 0x0a4b0, 0x0aa50, 0x0b255, 0x06d20, 0x0ada0, //2040-2049
    0x04b63, 0x09370,                                                                         //2050-2051
};

static const uint32_t lunar_year_info2 = 0x48010000;

/*
 * Calendar / lunar clock state.
 * month: 0-11, date: 0-30, wday: 0=Sunday.
 * l_month: bit 0x80 = leap month, low bits = month index.
 */
int year=2025, month=0, date=0, wday=3;
int l_year=4, l_month=11, l_date=1;
int hour=0, minute=0, second=0;
int cal_minute=-1;

/* UI state (shared with the command handlers below) */
#define FACE_COUNT 15
static int clock_face = 0;          // 0..FACE_COUNT-1
static int sleep_begin = -1;        // quiet hours start (0..23), -1 = disabled
static int sleep_end = -1;          // quiet hours end   (0..23), -1 = disabled
static char ev_text[40];            // countdown event title (UTF-8)
static int  ev_day = 0;             // countdown event day (serial), 0 = none
static char note_text[96];          // free note (UTF-8)
static u16  timer_total = 0;        // countdown total minutes
static u16  timer_rem = 0;          // countdown remaining minutes
static u8   timer_state = 0;        // 0=idle, 1=running, 2=paused, 3=done
static int16_t tz2_offset_min = 120;// 2nd timezone delta from local (default +2h Tokyo)
static char tz2_label[12] = "TOKYO";
int clock_img_rx = 0;                    // an image transfer is in progress
static u8 epd_refreshing = 0;


static int get_lunar_mdays(int mon, int *yinfo_out)
{
    int lflag = mon&0x80;
    mon &= 0x7f;

    int yinfo = lunar_year_info[l_year];
    if(lunar_year_info2&(1<<l_year))
        yinfo |= 0x10000;

    int mdays = 29;
    if(lflag){
        if(yinfo&0x10000) mdays += 1;
    }else{
        if(yinfo&(0x8000>>mon)) mdays += 1;
    }

    if(yinfo_out)
        *yinfo_out = yinfo;
    return mdays;
}


void ldate_inc(void)
{
    int lflag = l_month&0x80;
    int mon = l_month&0x7f;
    int yinfo;

    int mdays = get_lunar_mdays(l_month, &yinfo);

    l_date += 1;
    if(l_date==mdays){
        l_date = 0;
        mon += 1;
        if(lflag==0 && mon==(yinfo&0x0f)){
            lflag = 0x80;
            mon -= 1;
        }else{
            lflag = 0;
        }
        if(mon==12){
            mon = 0;
            l_year += 1;
        }
        l_month = lflag|mon;
    }
}


/* Days since a fixed epoch; used for countdown math. m/d are 1-based. */
static int day_serial(int y, int m, int d)
{
    static const int t[12] = {0,31,59,90,120,151,181,212,243,273,304,334};
    int days = y*365 + (y-1)/4 - (y-1)/100 + (y-1)/400 + t[m-1] + d;

    if(m>2 && ((y%4==0 && y%100!=0) || y%400==0))
        days += 1;
    return days;
}


static int get_month_day(int mon)
{
    uint8_t d2m[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    int is_leap = (year%4)? 0 : (year%100)? 1: (year%400)? 0: 1;
    d2m[1] += is_leap;

    if(mon<0 || mon>11)
        mon = 0;
    return d2m[mon];
}


void date_inc(void)
{
    wday += 1;
    if(wday>=7)
        wday = 0;

    date += 1;
    if(date==get_month_day(month)){
        date = 0;
        month += 1;
        if(month>=12){
            month = 0;
            year += 1;
        }
    }
}

// 0: no change, 1: minute, 2: 10 minutes, 3: hour, 4: day
int clock_update(int inc)
{
    int retv = 0;

    second += inc;
    if(second<60)
        return retv;
    second -= 60;

    minute += 1;
    retv = 1;
    if((minute%10)==0)
        retv = 2;

    if(cal_minute>=0)
        cal_minute += 1;

    if(timer_state==1 && timer_rem>0){
        timer_rem -= 1;
        if(timer_rem==0)
            timer_state = 3;
    }

    if(minute>=60){
        minute = 0;
        hour += 1;
        retv = 3;
        if(hour>=24){
            hour = 0;
            date_inc();
            ldate_inc();
            retv = 4;
        }
    }

    return retv;
}

void clock_set(uint8_t *buf)
{
    year   = buf[1] + buf[2]*256;
    month  = buf[3];
    date   = buf[4]-1;
    hour   = buf[5];
    minute = buf[6];
    second = buf[7];
    wday   = buf[8];
    l_year = buf[9];
    l_month= buf[10];
    l_date = buf[11]-1;

    cal_minute = 0;
    adc1_update();

    app_clock_timer_restart();
}


void clock_push(void)
{
    struct custs1_val_set_req *req = KE_MSG_ALLOC_DYN(CUSTS1_VAL_SET_REQ, prf_get_task_from_id(TASK_ID_CUSTS1), TASK_APP, custs1_val_set_req, 27);

    req->conidx = app_env->conidx;
    req->handle = SVC1_IDX_LONG_VALUE_VAL;
    req->length = 27;
    req->value[0] = year&0xff;
    req->value[1] = year>>8;
    req->value[2] = month;
    req->value[3] = date+1;
    req->value[4] = hour;
    req->value[5] = minute;
    req->value[6] = clock_live_second();
    req->value[7] = (cal_minute&0xff);
    req->value[8] = (cal_minute>>8 )&0xff;
    req->value[9] = (cal_minute>>16)&0xff;
    req->value[10]= (cal_minute>>24)&0xff;
    req->value[11] = (clock_fixup_value&0xff);
    req->value[12] = (clock_fixup_value>>8 )&0xff;
    req->value[13] = ui_w&0xff;
    req->value[14] = (ui_w>>8)&0xff;
    req->value[15] = ui_h&0xff;
    req->value[16] = (ui_h>>8)&0xff;
    req->value[17] = scr_mode&0xff;
    req->value[18] = clock_face&0xff;
    req->value[19] = (uint8_t)(int8_t)tempreture;
    req->value[20] = timer_rem&0xff;
    req->value[21] = (timer_rem>>8)&0xff;
    req->value[22] = timer_state;
    req->value[23] = tz2_offset_min&0xff;
    req->value[24] = (tz2_offset_min>>8)&0xff;
    req->value[25] = EPD_VERSION&0xff;
    req->value[26] = (EPD_VERSION>>8)&0xff;
    KE_MSG_SEND(req);
}


void clock_print(void)
{
    printk("\n%04d-%02d-%02d %02d:%02d:%02d  L: %d-%d\n", year, month+1, date+1, hour, minute, second, l_month+1, l_date+1);
}


/****************************************************************************************/

static uint8_t batt_cal(uint16_t adc_sample)
{
    uint8_t batt_lvl;

    if (adc_sample > 1705)
        batt_lvl = 100;
    else if (adc_sample <= 1705 && adc_sample > 1584)
        batt_lvl = 28 + (uint8_t)(( ( ((adc_sample - 1584) << 16) / (1705 - 1584) ) * 72 ) >> 16) ;
    else if (adc_sample <= 1584 && adc_sample > 1360)
        batt_lvl = 4 + (uint8_t)(( ( ((adc_sample - 1360) << 16) / (1584 - 1360) ) * 24 ) >> 16) ;
    else if (adc_sample <= 1360 && adc_sample > 1136)
        batt_lvl = (uint8_t)(( ( ((adc_sample - 1136) << 16) / (1360 - 1136) ) * 4 ) >> 16) ;
    else
        batt_lvl = 0;

    return batt_lvl;
}


/* Small battery icon, terminal on the right. */
static void draw_batt_icon(int x, int y, int pct)
{
    int p;

    if(pct>100) pct = 100;
    if(pct<0)   pct = 0;
    p = pct/10;
    if(p>10) p = 10;

    draw_rect(x, y-4, x+14, y+4, BLACK);
    draw_box(x+16, y-1, x+17, y+1, BLACK);
    if(p>0)
        draw_box(x+12-p, y-2, x+12, y+2, BLACK);
}


const u8 font_bt[] = {
    0x08, 0x08, 0x0f, 0x00, 0x00,
    0x10, 0x18, 0x14, 0x92, 0x51, 0x32, 0x14, 0x18,
    0x14, 0x32, 0x51, 0x92, 0x14, 0x18, 0x10,
};

static __attribute__((noinline)) void draw_line(int x0, int y0, int x1, int y1, int color);

static __attribute__((noinline)) void draw_bt_status(int x, int y, int color)
{
    fb_draw_font_info(x, y, font_bt, color);
    if(app_connection_idx == -1){
        // Small crisp 'x' at bottom-right of the 8x15 rune for disconnected state
        draw_line(x + 7, y + 10, x + 10, y + 13, color);
        draw_line(x + 10, y + 10, x + 7, y + 13, color);
    }
}

static __attribute__((noinline)) void draw_center_box(int x, int w, int y, char *str, int color)
{
    int dx = x + (w - text_width(str)) / 2;
    draw_text(dx < 0 ? 0 : dx, y, str, color);
}

static __attribute__((noinline)) void draw_center(int y, char *str, int color)
{
    draw_center_box(0, ui_w, y, str, color);
}

static __attribute__((noinline)) void draw_round_box(int x1, int y1, int x2, int y2, int color)
{
    draw_box(x1+1, y1, x2-1, y1, color);
    draw_box(x1, y1+1, x2, y2-1, color);
    draw_box(x1+1, y2, x2-1, y2, color);
}

static __attribute__((noinline)) void draw_round_rect(int x1, int y1, int x2, int y2, int color)
{
    draw_hline(y1, x1+1, x2-1, color);
    draw_hline(y2, x1+1, x2-1, color);
    draw_vline(x1, y1+1, y2-1, color);
    draw_vline(x2, y1+1, y2-1, color);
}


/****************************************************************************************/
/* Flash-stored custom picture (face 2)                                                 */

#define IMG_MAGIC   0x32434d48u     // "HMC2"
#define IMG_ADDR    0x3b000         // spare 4K sectors after the OTA/panel config area
#define IMG_BW_OFF  16
#define IMG_RR_OFF  0x2000

static int img_valid = 0;

static void img_save(void)
{
    u8 hdr[16];
    int i;

    fspi_init();
    sf_sector_erase(ERASE_4K, IMG_ADDR+0x0000, 1);
    sf_sector_erase(ERASE_4K, IMG_ADDR+0x1000, 1);
    sf_sector_erase(ERASE_4K, IMG_ADDR+0x2000, 1);
    sf_sector_erase(ERASE_4K, IMG_ADDR+0x3000, 1);

    memset(hdr, 0, sizeof(hdr));
    *(u32*)hdr = IMG_MAGIC;
    hdr[4] = ui_w&0xff;
    hdr[5] = ui_h&0xff;
    hdr[6] = (scr_mode&EPD_BWR)? 1: 0;
    sf_page_write(IMG_ADDR, hdr, 16);
    sf_wait();

    for(i=0; i<fb_bytes; ){
        int addr = IMG_ADDR+IMG_BW_OFF+i;
        int n = 256-(addr&0xff);
        if(n>fb_bytes-i) n = fb_bytes-i;
        sf_page_write(addr, fb_bw+i, n);
        sf_wait();
        i += n;
    }
    for(i=0; i<fb_bytes; ){
        int addr = IMG_ADDR+IMG_RR_OFF+i;
        int n = 256-(addr&0xff);
        if(n>fb_bytes-i) n = fb_bytes-i;
        sf_page_write(addr, fb_rr+i, n);
        sf_wait();
        i += n;
    }

    fspi_exit();
    img_valid = 1;
}


static int img_load(void)
{
    u8 hdr[16];

    if(!img_valid){
        fspi_init();
        sf_read(IMG_ADDR, 16, hdr);
        if(*(u32*)hdr!=IMG_MAGIC || hdr[4]!=(ui_w&0xff) || hdr[5]!=(ui_h&0xff)){
            fspi_exit();
            return 0;
        }
        sf_read(IMG_ADDR+IMG_BW_OFF, fb_bytes, fb_bw);
        if(scr_mode&EPD_BWR)
            sf_read(IMG_ADDR+IMG_RR_OFF, fb_bytes, fb_rr);
        fspi_exit();
        img_valid = 1;
    }
    return 1;
}


/****************************************************************************************/
/* Wear-leveled non-volatile clock & settings store (0x3f000..0x3ffff, 32 x 128B slots) */

#define NV_MAGIC    0x544D4843u     // "CHMT"
#define NV_ADDR     0x3f000         // unused 4K sector above IMG_ADDR (0x3b000..0x3efff)
#define NV_SLOT_SZ  128
#define NV_SLOTS    (4096 / NV_SLOT_SZ)

typedef struct {
    uint32_t magic;
    uint32_t seq;
    int32_t  vals[14];
    int16_t  tz2_offset_min;
    int8_t   sleep_begin;
    int8_t   sleep_end;
    uint8_t  h24_format;
    uint8_t  res[3];
    char     tz2_label[12];
    char     ev_text[40];
    uint32_t crc;
} clock_nv_t;

static int * const nv_i32_ptrs[14] = {
    &cal_minute, &clock_fixup_value, &ev_day,
    &year, &month, &date, &hour, &minute, &second, &wday,
    &l_year, &l_month, &l_date, &clock_face,
};

static uint32_t nv_seq = 0;
static uint8_t  nv_next_slot = 0;
static uint8_t  nv_dirty = 0;

static int clock_nv_valid(const clock_nv_t *r)
{
    if(r->magic != NV_MAGIC || r->vals[0] < 0)
        return 0;
    if((uint32_t)(r->vals[3] - 2020) >= 80u || (uint32_t)r->vals[4] >= 12u || (uint32_t)r->vals[5] >= 31u)
        return 0;
    if((uint32_t)r->vals[6] >= 24u || (uint32_t)r->vals[7] >= 60u || (uint32_t)r->vals[8] >= 60u || (uint32_t)r->vals[9] >= 7u)
        return 0;
    if((uint32_t)r->vals[10] >= 32u || (uint32_t)(r->vals[11] & 0x7f) >= 12u || (uint32_t)r->vals[12] >= 30u)
        return 0;
    if((uint32_t)r->vals[13] >= FACE_COUNT || r->tz2_offset_min < -840 || r->tz2_offset_min > 840)
        return 0;
    return crc32(0, r, sizeof(*r) - 4) == r->crc;
}

static __attribute__((noinline)) void clock_nv_write(void)
{
    clock_nv_t rec;
    int i;

    memset(&rec, 0, sizeof(rec));
    rec.magic = NV_MAGIC;
    rec.seq   = ++nv_seq;
    for(i = 0; i < 14; i++)
        rec.vals[i] = *nv_i32_ptrs[i];
    rec.sleep_begin = (int8_t)sleep_begin;
    rec.sleep_end   = (int8_t)sleep_end;
    rec.h24_format  = h24_format ? 1 : 0;
    rec.tz2_offset_min = tz2_offset_min;
    memcpy(rec.tz2_label, tz2_label, sizeof(rec.tz2_label) - 1);
    memcpy(rec.ev_text, ev_text, sizeof(rec.ev_text) - 1);
    rec.crc = crc32(0, &rec, sizeof(rec) - 4);

    fspi_init();
    if(nv_next_slot >= NV_SLOTS){
        sf_sector_erase(ERASE_4K, NV_ADDR, 1);
        nv_next_slot = 0;
    }
    sf_page_write(NV_ADDR + (int)nv_next_slot * NV_SLOT_SZ, (u8 *)&rec, NV_SLOT_SZ);
    sf_wait();
    fspi_exit();

    nv_next_slot++;
    nv_dirty = 0;
}

void clock_nv_load(void)
{
    clock_nv_t rec;
    uint32_t best_seq = 0;
    int i, last_used = -1, best_idx = -1;

    (void)sizeof(char[(sizeof(clock_nv_t) == NV_SLOT_SZ) ? 1 : -1]);

    fspi_init();
    for(i = 0; i < NV_SLOTS; i++){
        const uint32_t *w = (const uint32_t *)&rec;
        int j;
        sf_read(NV_ADDR + i * NV_SLOT_SZ, NV_SLOT_SZ, (u8 *)&rec);
        for(j = 0; j < NV_SLOT_SZ / 4; j++){
            if(w[j] != 0xffffffffu){
                last_used = i;
                break;
            }
        }
        if(clock_nv_valid(&rec) && (best_idx < 0 || rec.seq > best_seq)){
            best_seq = rec.seq;
            best_idx = i;
        }
    }
    if(best_idx >= 0)
        sf_read(NV_ADDR + best_idx * NV_SLOT_SZ, NV_SLOT_SZ, (u8 *)&rec);
    fspi_exit();

    nv_next_slot = (uint8_t)(last_used + 1);
    if(best_idx < 0)
        return;

    nv_seq = rec.seq;
    for(i = 0; i < 14; i++)
        *nv_i32_ptrs[i] = rec.vals[i];
    h24_format = rec.h24_format ? 1 : 0;
    sleep_begin = ((uint32_t)rec.sleep_begin < 24u) ? rec.sleep_begin : -1;
    sleep_end   = ((uint32_t)rec.sleep_end < 24u) ? rec.sleep_end : -1;
    tz2_offset_min = rec.tz2_offset_min;
    memcpy(tz2_label, rec.tz2_label, sizeof(tz2_label));
    tz2_label[sizeof(tz2_label) - 1] = 0;
    memcpy(ev_text, rec.ev_text, sizeof(ev_text));
    ev_text[sizeof(ev_text) - 1] = 0;
}

void clock_nv_save(void)
{
    if(cal_minute < 0)
        return;
    /* SPI Flash shares P0_0/P0_5/P0_6 with the EPD; defer while EPD or OTA owns the bus. */
    if(ota_state || epd_refreshing || anim_active){
        nv_dirty = 1;
        return;
    }
    clock_nv_write();
}


/****************************************************************************************/
/* Faces                                                                                */

static char *wday_vn[7] = {
    "Chủ Nhật", "Thứ 2", "Thứ 3", "Thứ 4", "Thứ 5", "Thứ 6", "Thứ 7",
};


static __attribute__((noinline)) void fmt_volt(char *buf)
{
    int bv = (batt_mv + 5) / 10;
    sprintf(buf, "%d.%02dV", bv / 100, bv % 100);
}

static __attribute__((noinline)) void fmt_hhmm(char *buf, int h, int m)
{
    sprintf(buf, "%02d:%02d", h, m);
}

static __attribute__((noinline)) void fmt_clock_str(char *buf)
{
    if(h24_format){
        fmt_hhmm(buf, hour, minute);
    }else{
        int h = (hour % 12 == 0) ? 12 : (hour % 12);
        sprintf(buf, "%2d:%02d", h, minute);
    }
}

static __attribute__((noinline)) int draw_am_badge(int x, int y)
{
    int am_r = x + text_width("ÂM") + 5;
    draw_round_box(x, y - 1, am_r, y + 14, BLACK);
    draw_text(x + 3, y, "ÂM", WHITE);
    return am_r;
}

static __attribute__((noinline)) void draw_ampm_badge(int px, int py)
{
    char *ampm = (hour >= 12) ? "CH" : "SA";
    draw_round_box(px, py, px + text_width(ampm) + 6, py + 13, BLACK);
    draw_text(px + 3, py, ampm, WHITE);
}

static __attribute__((noinline)) void fmt_lunar(char *buf)
{
    if(l_month & 0x80)
        sprintf(buf, "%d/%dN", l_date + 1, (l_month & 0x7f) + 1);
    else
        sprintf(buf, "%d/%d", l_date + 1, (l_month & 0x7f) + 1);
}

static __attribute__((noinline)) void fb_clear(void)
{
    memset(fb_bw, 0xff, fb_bytes);
    if(scr_mode & EPD_BWR)
        memset(fb_rr, 0x00, fb_bytes);
}

static __attribute__((noinline)) void epd_kick(int mode)
{
    epd_hw_open();
    epd_update_mode(mode);
    epd_init();
    epd_screen_update();
    epd_update();
}

/* Face 0: modern minimalist desk clock with header bar & footer pills */
static __attribute__((noinline)) void face_clock(void)
{
    char tbuf[48];
    int big, bh, cw, cx, cy, sy, div_top, div_bot;

    select_font(0);

    // Top bar: weekday + date on left, battery voltage + icon on right
    sprintf(tbuf, "%s, %d/%d/%d", (ui_w < 230 && wday == 0) ? "CN" : wday_vn[wday], date+1, month+1, year);
    draw_text(6, 2, tbuf, BLACK);

    draw_batt_icon(ui_w-24, 8, batt_pct);
    fmt_volt(tbuf);
    draw_text(ui_w-24-4-text_width(tbuf), 2, tbuf, BLACK);

    div_top = (ui_h>=120)? 19 : 17;
    div_bot = ui_h - ((ui_h>=120)? 24 : 22);
    draw_hline(div_top, 6, ui_w-7, BLACK);

    // Hero digital clock centered between dividers
    big = (ui_w >= 5*54+12 && (div_bot-div_top)>=72)? 3 : 1;
    bh  = (big==3)? 66 : 50;
    cy  = div_top + ((div_bot-div_top)-bh)/2 - 1;
    if(cy<div_top+1) cy = div_top+1;

    select_font(big);
    fmt_clock_str(tbuf);
    cw = text_width(tbuf);
    cx = (ui_w-cw)/2;
    if(!h24_format)
        cx -= 10;
    if(cx<4) cx = 4;
    draw_text(cx, cy, tbuf, BLACK);

    select_font(0);
    if(!h24_format)
        draw_ampm_badge(cx + cw + 4, cy + bh - 17);

    // Bottom footer: inverted AM badge + lunar date, plus sleep/BLE badges on right
    draw_hline(div_bot, 6, ui_w-7, BLACK);
    sy = div_bot + 4;
    if(sy+15>ui_h)
        sy = ui_h-15;

    int am_r = draw_am_badge(6, sy);
    {
        char lbuf[16];
        fmt_lunar(lbuf);
        sprintf(tbuf, "%s · %d°C", lbuf, tempreture);
    }
    draw_text(am_r+4, sy, tbuf, BLACK);

    {
        int right_x = ui_w-6;
        int left_end = am_r + 6 + text_width(tbuf);

        right_x -= 12;
        draw_bt_status(right_x, sy, BLACK);
        right_x -= 4;

        if(sleep_begin>=0 && sleep_end>=0 && sleep_begin!=sleep_end){
            char sbuf[16];
            int sw;
            sprintf(sbuf, "Ngủ %d-%d", sleep_begin, sleep_end);
            sw = text_width(sbuf)+8;
            if(right_x-sw > left_end+4){
                draw_round_rect(right_x-sw, sy-1, right_x, sy+14, BLACK);
                draw_text(right_x-sw+4, sy, sbuf, BLACK);
            }
        }
    }
}


static void draw_month_grid(int x0, int cell, int wy, int gy, int rh, int font_id, int y_lim)
{
    char tbuf[8];
    char *wd_short[7] = {"T2", "T3", "T4", "T5", "T6", "T7", "CN"};
    int first, col0, mdays, fh, d, i;

    select_font(0);
    draw_round_box(x0, wy, x0 + cell * 7 - 1, wy + 13, BLACK);
    for(i = 0; i < 7; i++){
        int w = text_width(wd_short[i]);
        draw_text(x0 + i * cell + (cell - w) / 2, wy, wd_short[i], WHITE);
    }

    first = ((wday - date) % 7 + 7) % 7;
    col0 = (first + 6) % 7;
    mdays = get_month_day(month);
    fh = (font_id == 5) ? 9 : 13;

    select_font(font_id);
    for(d = 0; d < mdays; d++){
        int idx = col0 + d;
        int r = idx / 7;
        int c = idx % 7;
        int y = gy + r * rh;
        int w;

        if(y + fh > y_lim)
            break;

        sprintf(tbuf, "%d", d + 1);
        w = text_width(tbuf);
        if(d == date){
            int box_bg = (scr_mode & EPD_BWR) ? RED : BLACK;
            int by1 = (font_id == 5) ? (y + 1) : (y - 1);
            int by2 = (font_id == 5) ? (y + rh - 1) : (y + 12);
            draw_round_box(x0 + c * cell + 2, by1, x0 + (c + 1) * cell - 3, by2, box_bg);
            draw_text(x0 + c * cell + (cell - w) / 2, y, tbuf, WHITE);
        }else{
            draw_text(x0 + c * cell + (cell - w) / 2, y, tbuf, BLACK);
        }
    }
    select_font(0);
}


/* Face 1: desk calendar card with inverted weekday strip & today pill */
static __attribute__((noinline)) void face_calendar(void)
{
    char tbuf[40];
    int cell, wy, gy, rh;

    select_font(0);

    // Top row: Month title + dark time pill
    sprintf(tbuf, "Tháng %d / %d", month+1, year);
    draw_text(6, 2, tbuf, BLACK);

    fmt_hhmm(tbuf, hour, minute);
    {
        int clk_w = text_width(tbuf);
        int px = ui_w-6-(clk_w+10);
        draw_bt_status(px-15, 1, BLACK);
        draw_round_box(px, 1, ui_w-6, 15, BLACK);
        draw_text(px+5, 1, tbuf, WHITE);
    }

    cell = ui_w/7;
    if(cell<1) cell = 1;
    wy = (ui_h>=120)? 21 : 18;
    gy = (ui_h>=120)? 39 : 35;
    rh = (ui_h-gy)/6;
    if(rh>14) rh = 14;
    if(rh<9)  rh = 9;

    // Compact panels use the 10px digit font so six rows still fit comfortably.
    draw_month_grid((ui_w - cell * 7) / 2, cell, wy, gy, rh, (ui_h < 120) ? 5 : 0, ui_h);
}


static __attribute__((noinline)) void draw_hdr_bar(const char *title, char *rtxt)
{
    int tx;
    select_font(0);
    draw_box(0, 0, ui_w-1, 16, BLACK);
    draw_text(6, 1, (char*)title, WHITE);
    tx = ui_w-6-text_width(rtxt);
    draw_text(tx, 1, rtxt, WHITE);
    draw_bt_status(tx-15, 1, WHITE);
}

/* Face 3: event countdown card + note */
static __attribute__((noinline)) void face_event(void)
{
    char tbuf[112];
    char *label;
    int dd = 0, has = 0, nw, lw, cx1, cx2, ny, lines;

    // Solid dark header bar with title + live time + BT status
    fmt_hhmm(tbuf, hour, minute);
    draw_hdr_bar("SỰ KIỆN", tbuf);

    // Right countdown card + left event title
    cx2 = ui_w-6;
    cx1 = cx2-74;
    draw_round_rect(cx1, 20, cx2, 59, BLACK);

    draw_text_wrapped(6, 22, cx1-12, 16, 2, ev_text[0]? ev_text : "Chưa đặt sự kiện", BLACK);

    if(ev_day){
        int cur = day_serial(year, month+1, date+1);
        dd = ev_day-cur;
        has = 1;
    }

    if(has){
        if(dd>=0){
            sprintf(tbuf, "%d", dd);
            label = "ngày nữa";
        }else{
            sprintf(tbuf, "%d", -dd);
            label = "ngày trước";
        }

        select_font(4);
        nw = text_width(tbuf);
        draw_text(cx1+(cx2-cx1-nw)/2, 21, tbuf, BLACK);
        select_font(0);
        lw = text_width(label);
        draw_text(cx1+(cx2-cx1-lw)/2, 44, label, BLACK);
    }else{
        lw = text_width("Chưa đặt");
        draw_text(cx1+(cx2-cx1-lw)/2, 33, "Chưa đặt", BLACK);
    }

    // Bottom note section (inline label allows 2 full wrapped lines)
    draw_hline(62, 6, ui_w-7, BLACK);
    ny = 66;
    lines = (ui_h-ny)/16;
    if(lines>3) lines = 3;
    if(lines<1) lines = 1;
    sprintf(tbuf, "Ghi chú: %s", note_text[0]? note_text : "(trống)");
    draw_text_wrapped(6, ny, ui_w-12, 16, lines, tbuf, BLACK);
}


/* Face 4: 2-column split dashboard + tear-off calendar card + 7-day strip */
static __attribute__((noinline)) void face_dashboard(void)
{
    char tbuf[48];
    char vbuf[16];
    char *wd_short[7] = {"T2", "T3", "T4", "T5", "T6", "T7", "CN"};
    int cx1, cx2, left_w, clk_w, cw, div_bot, cell, today_col, i;

    select_font(0);

    cx2 = ui_w-6;
    cx1 = cx2-74;
    left_w = cx1-12;
    div_bot = ui_h-24;

    // Left top row: AM badge + lunar date, and battery voltage on right
    {
        int am_r = draw_am_badge(6, 3);
        fmt_lunar(tbuf);
        draw_text(am_r+4, 3, tbuf, BLACK);
    }

    fmt_volt(vbuf);
    {
        int vx = cx1-4-text_width(vbuf);
        draw_text(vx, 3, vbuf, BLACK);
        draw_bt_status(vx-14, 2, BLACK);
    }
    draw_hline(20, 6, cx1-6, BLACK);

    // Left hero medium clock + subtle status line
    select_font(4);
    fmt_clock_str(tbuf);
    clk_w = text_width(tbuf);
    {
        int x0 = 6 + (left_w-clk_w)/2;
        if(!h24_format) x0 -= 10;
        if(x0<6) x0 = 6;
        draw_text(x0, 26, tbuf, BLACK);
        select_font(0);
        if(!h24_format)
            draw_text(x0+clk_w+3, 35, (hour>=12)? "CH" : "SA", BLACK);
    }

    if(sleep_begin>=0 && sleep_end>=0 && sleep_begin!=sleep_end)
        sprintf(tbuf, "%d°C · Ngủ %d-%d", tempreture, sleep_begin, sleep_end);
    else if(app_connection_idx!=-1)
        sprintf(tbuf, "%d°C · BLE nối", tempreture);
    else
        sprintf(tbuf, "%d°C · Tháng %d", tempreture, month+1);
    cw = text_width(tbuf);
    draw_text(6+(left_w-cw)/2, 57, tbuf, BLACK);

    // Right tear-off day card
    draw_round_rect(cx1, 3, cx2, div_bot-5, BLACK);
    draw_round_box(cx1, 3, cx2, 18, BLACK);
    sprintf(tbuf, "THÁNG %d", month+1);
    cw = text_width(tbuf);
    draw_text(cx1+(cx2-cx1-cw)/2, 3, tbuf, WHITE);

    select_font(4);
    sprintf(tbuf, "%d", date+1);
    cw = text_width(tbuf);
    draw_text(cx1+(cx2-cx1-cw)/2, 22, tbuf, BLACK);

    select_font(0);
    cw = text_width(wday_vn[wday]);
    draw_text(cx1+(cx2-cx1-cw)/2, 52, wday_vn[wday], BLACK);

    // Bottom 7-day strip
    draw_hline(div_bot-1, 6, ui_w-7, BLACK);
    cell = ui_w/7;
    if(cell<1) cell = 1;
    today_col = (wday+6)%7;
    for(i=0; i<7; i++){
        int w = text_width(wd_short[i]);
        int y = div_bot+4;
        if(i==today_col){
            draw_round_box(i*cell+3, y-1, (i+1)*cell-4, y+14, BLACK);
            draw_text(i*cell+(cell-w)/2, y, wd_short[i], WHITE);
        }else{
            draw_text(i*cell+(cell-w)/2, y, wd_short[i], BLACK);
        }
    }
}


/* Face 5: extra-large minimalist clock + single clean volt/date footer */
static __attribute__((noinline)) void face_minimal(void)
{
    char tbuf[48];
    char vbuf[16];
    char *wd_compact[7] = {"CN", "T2", "T3", "T4", "T5", "T6", "T7"};
    int big, bh, cw, cx, cy, div_bot, sy;

    div_bot = ui_h - 24;
    big = (ui_w >= 5*54+12 && div_bot >= 72)? 3 : 1;
    bh  = (big==3)? 66 : 50;
    cy  = (div_bot - bh)/2;
    if(cy < 4) cy = 4;

    select_font(big);
    fmt_clock_str(tbuf);
    cw = text_width(tbuf);
    cx = (ui_w-cw)/2;
    if(!h24_format){
        int max_cx = ui_w - cw - 30;
        cx -= 10;
        if(cx > max_cx) cx = max_cx;
    }
    if(cx<4) cx = 4;
    draw_text(cx, cy, tbuf, BLACK);

    select_font(0);
    if(!h24_format)
        draw_ampm_badge(cx + cw + 4, cy + bh - 17);

    draw_hline(div_bot, 10, ui_w-11, BLACK);
    draw_bt_status(ui_w-17, 4, BLACK);
    sy = div_bot+4;
    fmt_volt(vbuf);
    sprintf(tbuf, "%s %d/%d · %d/%d · %d°C · %s",
            wd_compact[wday], date+1, month+1, l_date+1, (l_month&0x7f)+1, tempreture, vbuf);
    if(text_width(tbuf) > ui_w - 10)
        sprintf(tbuf, "%s %d/%d · Âm %d/%d · %s",
                wd_compact[wday], date+1, month+1, l_date+1, (l_month&0x7f)+1, vbuf);
    draw_center(sy, tbuf, BLACK);
}


/* Face 6: full-screen notes & reminders board */
static __attribute__((noinline)) void face_notes(void)
{
    char tbuf[64];
    char vbuf[16];
    int ny, lines;

    fmt_volt(vbuf);
    if(ui_w < 230)
        sprintf(tbuf, "%02d:%02d · %s", hour, minute, vbuf);
    else
        sprintf(tbuf, "%02d:%02d · %d°C · %s", hour, minute, tempreture, vbuf);
    draw_hdr_bar("GHI CHÚ", tbuf);

    ny = 20;
    lines = (ui_h-ny)/16;
    if(lines>6) lines = 6;
    if(lines<1) lines = 1;

    if(note_text[0]){
        draw_text_wrapped(6, ny, ui_w-12, 16, lines, note_text, BLACK);
    }else{
        draw_center(36, "Chưa có ghi chú", BLACK);
        if(ev_day){
            int dd = ev_day - day_serial(year, month+1, date+1);
            sprintf(tbuf, "%s (%d ngày)", ev_text[0]? ev_text : "Sự kiện", dd>=0? dd : -dd);
            draw_center(56, tbuf, BLACK);
        }else{
            draw_center(56, "Gửi ghi chú từ app BLE", BLACK);
        }
        sprintf(tbuf, "%s, %d/%d/%d", wday_vn[wday], date+1, month+1, year);
        draw_center(ui_h-18, tbuf, BLACK);
    }
}


static void draw_progress_bar(int x, int y, int w, int h, int val, int maxv)
{
    int inner = w-4;
    int fill;

    draw_round_rect(x, y, x+w-1, y+h-1, BLACK);
    if(maxv<=0) maxv = 1;
    if(val<0) val = 0;
    if(val>maxv) val = maxv;
    fill = (inner * val) / maxv;
    if(fill>0)
        draw_box(x+2, y+2, x+2+fill-1, y+h-3, BLACK);
}


/* Face 7: Pomodoro / minute countdown timer */
static __attribute__((noinline)) void face_timer(void)
{
    char tbuf[48];
    char vbuf[16];
    int th, tm, cw, bar_w, elapsed;
    const char *st_label;

    fmt_volt(vbuf);
    sprintf(tbuf, "%02d:%02d · %s", hour, minute, vbuf);
    draw_hdr_bar("ĐẾM NGƯỢC", tbuf);

    th = timer_rem / 60;
    tm = timer_rem % 60;
    if(timer_state==0 && timer_total==0){
        strcpy(tbuf, "25:00");
        st_label = "Sẵn sàng (đặt từ app)";
    }else if(th>0){
        sprintf(tbuf, "%2d:%02d", th, tm);
        st_label = (timer_state==1)? "Đang chạy" : (timer_state==2)? "Tạm dừng" : "HẾT GIỜ!";
    }else{
        sprintf(tbuf, "%02d:00", tm);
        st_label = (timer_state==1)? "Đang chạy" : (timer_state==2)? "Tạm dừng" : "HẾT GIỜ!";
    }

    select_font(1);
    cw = text_width(tbuf);
    draw_text((ui_w-cw)/2, 20, tbuf, BLACK);

    select_font(0);
    bar_w = ui_w-24;
    elapsed = (timer_total>0)? (timer_total - timer_rem) : 0;
    draw_progress_bar(12, 74, bar_w, 9, elapsed, (timer_total>0)? timer_total : 1);

    if(timer_state==3){
        int sw = text_width((char*)st_label)+10;
        int sx = (ui_w-sw)/2;
        draw_round_box(sx, ui_h-17, sx+sw, ui_h-3, BLACK);
        draw_text(sx+5, ui_h-16, (char*)st_label, WHITE);
    }else if(timer_total>0){
        sprintf(tbuf, "%s · %d/%d phút", st_label, timer_rem, timer_total);
        draw_center(ui_h-16, tbuf, BLACK);
    }else{
        draw_center(ui_h-16, (char*)st_label, BLACK);
    }
}


/* Face 8: day/month/year progress + system telemetry */
static __attribute__((noinline)) void face_progress(void)
{
    char tbuf[48];
    char vbuf[16];
    int mdays = get_month_day(month);
    int is_leap = (year%4)? 0 : (year%100)? 1 : (year%400)? 0 : 1;
    int ydays = 365 + is_leap;
    int doy = day_serial(year, month+1, date+1) - day_serial(year, 1, 1) + 1;
    int dmin = hour*60 + minute;
    int bx = 50, bw = ui_w - bx - 66;

    fmt_hhmm(tbuf, hour, minute);
    draw_hdr_bar("TIẾN ĐỘ", tbuf);

    draw_text(6, 22, "Ngày", BLACK);
    draw_progress_bar(bx, 24, bw, 9, dmin, 1440);
    sprintf(tbuf, "%d%%", (dmin*100)/1440);
    draw_text(ui_w-6-text_width(tbuf), 22, tbuf, BLACK);

    draw_text(6, 40, "Tháng", BLACK);
    draw_progress_bar(bx, 42, bw, 9, date+1, mdays);
    sprintf(tbuf, "%d/%d", date+1, mdays);
    draw_text(ui_w-6-text_width(tbuf), 40, tbuf, BLACK);

    draw_text(6, 58, "Năm", BLACK);
    draw_progress_bar(bx, 60, bw, 9, doy, ydays);
    sprintf(tbuf, "%d/%d", doy, ydays);
    draw_text(ui_w-6-text_width(tbuf), 58, tbuf, BLACK);

    draw_hline(ui_h-22, 6, ui_w-7, BLACK);
    fmt_volt(vbuf);
    sprintf(tbuf, "Pin %s · %d°C · Fix %ds", vbuf, tempreture, clock_fixup_value>>12);
    draw_center(ui_h-17, tbuf, BLACK);
}


/* Face 9: dual world clock (local + configurable 2nd timezone) */
static __attribute__((noinline)) void face_world(void)
{
    char tbuf[48];
    char vbuf[16];
    int total2 = hour*60 + minute + tz2_offset_min;
    int day_shift = 0;
    int h2, m2, card_w, lx1, lx2, rx1, rx2, cw;
    const char *shift_str;

    while(total2<0){ total2 += 1440; day_shift -= 1; }
    while(total2>=1440){ total2 -= 1440; day_shift += 1; }
    h2 = total2/60;
    m2 = total2%60;
    shift_str = (ui_w < 230)
        ? ((day_shift>0)? "Mai" : (day_shift<0)? "Qua" : "Nay")
        : ((day_shift>0)? "Ngày mai" : (day_shift<0)? "Hôm qua" : "Hôm nay");

    fmt_volt(vbuf);
    sprintf(tbuf, "%d°C · %s", tempreture, vbuf);
    draw_hdr_bar("GIỜ KÉP", tbuf);

    card_w = (ui_w-18)/2;
    lx1 = 6;
    lx2 = lx1+card_w-1;
    rx1 = lx2+6;
    rx2 = rx1+card_w-1;

    // Local card
    draw_round_rect(lx1, 22, lx2, ui_h-5, BLACK);
    draw_round_box(lx1, 22, lx2, 36, BLACK);
    draw_center_box(lx1, card_w, 22, "VIỆT NAM", WHITE);
    select_font(4);
    fmt_hhmm(tbuf, hour, minute);
    draw_center_box(lx1, card_w, 43, tbuf, BLACK);
    select_font(0);
    sprintf(tbuf, "%d/%d/%d", date+1, month+1, year);
    draw_center_box(lx1, card_w, ui_h-22, tbuf, BLACK);

    // 2nd timezone card
    draw_round_rect(rx1, 22, rx2, ui_h-5, BLACK);
    draw_round_box(rx1, 22, rx2, 36, BLACK);
    draw_center_box(rx1, card_w, 22, tz2_label, WHITE);
    select_font(4);
    fmt_hhmm(tbuf, h2, m2);
    draw_center_box(rx1, card_w, 43, tbuf, BLACK);
    select_font(0);
    sprintf(tbuf, "%s (%+dh)", shift_str, tz2_offset_min/60);
    draw_center_box(rx1, card_w, ui_h-22, tbuf, BLACK);
}


static __attribute__((noinline)) void draw_line(int x0, int y0, int x1, int y1, int color)
{
    int dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    int dy = -((y1 > y0) ? (y1 - y0) : (y0 - y1));
    int sx = (x0 < x1) ? 1 : -1;
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx + dy;

    while(1){
        draw_pixel(x0, y0, color);
        if(x0 == x1 && y0 == y1)
            break;
        {
            int e2 = 2 * err;
            if(e2 >= dy){ err += dy; x0 += sx; }
            if(e2 <= dx){ err += dx; y0 += sy; }
        }
    }
}

static void draw_circle(int cx, int cy, int r, int color)
{
    int x = r, y = 0, err = 1 - x;
    while(x >= y){
        draw_pixel(cx + x, cy + y, color);
        draw_pixel(cx + y, cy + x, color);
        draw_pixel(cx - y, cy + x, color);
        draw_pixel(cx - x, cy + y, color);
        draw_pixel(cx - x, cy - y, color);
        draw_pixel(cx - y, cy - x, color);
        draw_pixel(cx + y, cy - x, color);
        draw_pixel(cx + x, cy - y, color);
        y++;
        if(err < 0){
            err += 2 * y + 1;
        }else{
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

/* Quarter-wave sin(0..90 deg in 6 deg steps) scaled by 255 */
static const u8 sin6_q8[16] = {
    0, 27, 53, 79, 104, 128, 150, 171,
    190, 206, 221, 233, 243, 250, 254, 255
};

static __attribute__((noinline)) void ang6_xy(int cx, int cy, int r, int step, int *ox, int *oy)
{
    int q, i, sx, sy, s, c;
    step = ((step % 60) + 60) % 60;
    q = step / 15;
    i = step % 15;
    if(q == 0){
        s = sin6_q8[i]; c = sin6_q8[15 - i];
        sx = 1; sy = -1;
    }else if(q == 1){
        s = sin6_q8[15 - i]; c = sin6_q8[i];
        sx = 1; sy = 1;
    }else if(q == 2){
        s = sin6_q8[i]; c = sin6_q8[15 - i];
        sx = -1; sy = 1;
    }else{
        s = sin6_q8[15 - i]; c = sin6_q8[i];
        sx = -1; sy = -1;
    }
    *ox = cx + sx * ((q & 1) ? (r * c + 127) / 255 : (r * s + 127) / 255);
    *oy = cy + sy * ((q & 1) ? (r * s + 127) / 255 : (r * c + 127) / 255);
}

static const u8 bmp_horse_44x32[] = {
    0x00, 0x00, 0x00, 0x00, 0x3f, 0x80, 0x00, 0x00, 0x00, 0x00, 0x7f, 0x80,
    0x00, 0x00, 0x00, 0x03, 0xff, 0x80, 0x00, 0x00, 0x00, 0x03, 0xff, 0xc0,
    0x00, 0x00, 0x00, 0x03, 0xff, 0xc0, 0x00, 0x00, 0x00, 0x07, 0xff, 0xc0,
    0x00, 0x00, 0x00, 0x07, 0xff, 0xe0, 0x00, 0x00, 0x00, 0x0f, 0xff, 0xe0,
    0x00, 0x00, 0x00, 0x1f, 0xf9, 0xf0, 0x00, 0x00, 0x00, 0x0f, 0xf8, 0xf0,
    0x00, 0x00, 0xff, 0xff, 0xf8, 0x70, 0x00, 0x1f, 0xff, 0xf6, 0xf8, 0x00,
    0x00, 0x3f, 0xdf, 0xb6, 0xf8, 0x00, 0x0f, 0xff, 0xb7, 0xbb, 0x78, 0x00,
    0x3f, 0xff, 0xab, 0xff, 0x98, 0x00, 0x7f, 0xc7, 0xaf, 0xaf, 0xf8, 0x00,
    0xbf, 0x07, 0xb7, 0xfe, 0x7e, 0x80, 0x3a, 0x07, 0xff, 0xe9, 0xff, 0xc0,
    0x54, 0x07, 0xff, 0xff, 0xff, 0xc0, 0x00, 0x07, 0x9f, 0xfc, 0xf1, 0x80,
    0x00, 0x1f, 0x9e, 0x00, 0x71, 0x80, 0x00, 0x1f, 0x0e, 0x00, 0x3b, 0x80,
    0x00, 0x1c, 0x0e, 0x00, 0x1b, 0x80, 0x00, 0x30, 0x0c, 0x00, 0x1f, 0x00,
    0x00, 0x30, 0x0e, 0x00, 0x0f, 0x00, 0x00, 0x30, 0x07, 0x00, 0x06, 0x00,
    0x00, 0x70, 0x03, 0x80, 0x07, 0x00, 0x00, 0x78, 0x03, 0xc0, 0x03, 0xc0,
    0x00, 0x78, 0x03, 0xe0, 0x03, 0xc0, 0x00, 0x38, 0x01, 0xe0, 0x00, 0x80,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static const u8 bmp_pet_48x40[] = {
    0x00, 0x00, 0x00, 0x3f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x60, 0x00,
    0x00, 0x00, 0x00, 0x80, 0x18, 0x00, 0x00, 0x00, 0x03, 0x00, 0xec, 0x00,
    0x00, 0x00, 0x3e, 0x83, 0x04, 0x00, 0x01, 0x9f, 0x82, 0x0c, 0x0c, 0x00,
    0x02, 0x01, 0x83, 0x10, 0x3c, 0x00, 0x06, 0x06, 0x6e, 0xe3, 0xff, 0x80,
    0x74, 0x00, 0x11, 0xdc, 0x00, 0x38, 0xe4, 0x04, 0x08, 0xff, 0x80, 0x06,
    0x9c, 0x07, 0xfb, 0xff, 0xc0, 0x03, 0x85, 0xf0, 0x1c, 0x00, 0x3c, 0x03,
    0x84, 0x00, 0xe4, 0x00, 0x03, 0x83, 0x87, 0x1f, 0xd8, 0x00, 0x1c, 0x67,
    0x80, 0xe7, 0x08, 0x00, 0xe0, 0x1d, 0x80, 0x06, 0x08, 0x0e, 0x00, 0x09,
    0xc0, 0x0c, 0x18, 0x70, 0x00, 0x01, 0x78, 0x08, 0x17, 0x80, 0x00, 0x07,
    0x4e, 0x10, 0x12, 0x00, 0x00, 0x1e, 0x47, 0xf0, 0x12, 0x00, 0x01, 0xc2,
    0x47, 0x20, 0x12, 0x00, 0x0f, 0xc2, 0x47, 0x20, 0x22, 0x00, 0x71, 0xc2,
    0x47, 0x20, 0x22, 0x03, 0xf1, 0xc2, 0x47, 0x10, 0x32, 0x38, 0x71, 0xc2,
    0x47, 0x10, 0x6f, 0xd8, 0x71, 0xc2, 0x47, 0x18, 0xe2, 0x18, 0x71, 0xc2,
    0x47, 0x1d, 0xe2, 0x18, 0x71, 0xc2, 0x47, 0x1e, 0xe2, 0x18, 0x71, 0xc2,
    0x47, 0x18, 0xe2, 0x18, 0x71, 0xc2, 0x47, 0x18, 0xe2, 0x18, 0x71, 0xc2,
    0x47, 0x18, 0xe2, 0x18, 0x71, 0xc2, 0x77, 0x18, 0xe2, 0x18, 0x71, 0xc2,
    0x0f, 0x18, 0xe2, 0x18, 0x71, 0xce, 0x03, 0x98, 0xe2, 0x18, 0x71, 0xf0,
    0x00, 0xf8, 0xe2, 0x18, 0x73, 0x80, 0x00, 0x1c, 0xe2, 0x18, 0x78, 0x00,
    0x00, 0x03, 0xe2, 0x19, 0xc0, 0x00, 0x00, 0x00, 0xe2, 0x1e, 0x00, 0x00,
    0x00, 0x00, 0x1a, 0x70, 0x00, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00,
};


static __attribute__((noinline)) void face_analog(void)
{
    char tbuf[40], vbuf[16];
    int cy = ui_h / 2;
    int r = (cy - 6 < 46) ? (cy - 6) : 46;
    int cx = r + 5;
    int rx = cx + r + 8;
    int rw = ui_w - rx - 4;
    int hstep = (hour % 12) * 5 + minute / 12;
    int i, x1, y1, x2, y2, cw;

    draw_circle(cx, cy, r, BLACK);
    draw_circle(cx, cy, r - 2, BLACK);
    for(i = 0; i < 12; i++){
        int ir = (i % 3 == 0) ? (r - 9) : (r - 6);
        ang6_xy(cx, cy, ir, i * 5, &x1, &y1);
        ang6_xy(cx, cy, r - 3, i * 5, &x2, &y2);
        draw_line(x1, y1, x2, y2, BLACK);
    }

    ang6_xy(cx, cy, (r * 52) / 100, hstep, &x1, &y1);
    draw_line(cx, cy, x1, y1, BLACK);
    draw_line(cx + 1, cy, x1 + 1, y1, BLACK);
    draw_line(cx, cy + 1, x1, y1 + 1, BLACK);

    ang6_xy(cx, cy, (r * 76) / 100, minute, &x2, &y2);
    draw_line(cx, cy, x2, y2, (scr_mode & EPD_BWR) ? RED : BLACK);
    draw_box(cx - 2, cy - 2, cx + 2, cy + 2, BLACK);

    select_font(4);
    fmt_clock_str(tbuf);
    draw_center_box(rx, rw, 10, tbuf, BLACK);
    draw_bt_status(ui_w - 15, 2, BLACK);

    draw_hline(34, rx + 4, ui_w - 6, BLACK);
    select_font(0);
    draw_center_box(rx, rw, 39, wday_vn[wday], BLACK);

    sprintf(tbuf, "%02d/%02d/%04d", date + 1, month + 1, year);
    draw_center_box(rx, rw, 55, tbuf, BLACK);

    sprintf(tbuf, "Âm: %d/%d", l_date + 1, (l_month & 0x7f) + 1);
    draw_center_box(rx, rw, 70, tbuf, BLACK);

    fmt_volt(vbuf);
    sprintf(tbuf, "%s · %d°C", vbuf, tempreture);
    draw_center_box(rx, rw, 85, tbuf, BLACK);
}


static __attribute__((noinline)) void face_horse(void)
{
    char tbuf[40], vbuf[16];
    int div_y = ui_h - 24;
    int col1_w = (ui_w < 230) ? 50 : 54;
    int col2_x = col1_w + 4;
    int col2_w = (ui_w < 230) ? 60 : 64;
    int col3_x = col2_x + col2_w + 4;
    int col3_w = ui_w - col3_x - 3;
    int day_color;

    // Left column: stacked century/year + weekday
    select_font(4);
    sprintf(tbuf, "%02d", year / 100);
    draw_center_box(2, col1_w, 4, tbuf, BLACK);
    draw_hline(26, 14, col1_w - 10, BLACK);
    sprintf(tbuf, "%02d", year % 100);
    draw_center_box(2, col1_w, 30, tbuf, BLACK);

    select_font(0);
    draw_center_box(2, col1_w, 57, (ui_w < 230 && wday == 0) ? "CN" : wday_vn[wday], BLACK);
    draw_vline(col2_x - 2, 4, div_y - 3, BLACK);

    // Middle column: Month title + 44x32 horse mascot + digital time
    sprintf(tbuf, "Tháng %02d", month + 1);
    draw_center_box(col2_x, col2_w, 4, tbuf, BLACK);
    draw_bitmap_mono(col2_x + (col2_w - 44) / 2, 21, 44, 32, bmp_horse_44x32, BLACK);
    fmt_clock_str(tbuf);
    draw_center_box(col2_x, col2_w, 57, tbuf, BLACK);
    draw_vline(col3_x - 2, 4, div_y - 3, BLACK);

    // Right column: giant solar day number
    select_font(1);
    sprintf(tbuf, "%d", date + 1);
    day_color = (wday == 0 && (scr_mode & EPD_BWR)) ? RED : BLACK;
    draw_center_box(col3_x, col3_w, 13, tbuf, day_color);

    // Bottom bar: lunar date + battery voltage/icon + temperature
    select_font(0);
    draw_hline(div_y, 6, ui_w - 7, BLACK);
    {
        char lbuf[16];
        fmt_lunar(lbuf);
        sprintf(tbuf, "Âm: %s", lbuf);
    }
    draw_text(6, div_y + 4, tbuf, BLACK);

    fmt_volt(vbuf);
    draw_text(ui_w / 2 - 22, div_y + 4, vbuf, BLACK);
    draw_batt_icon(ui_w / 2 + 16, div_y + 10, batt_pct);

    sprintf(tbuf, "%d°C", tempreture);
    {
        int tx = ui_w - 6 - text_width(tbuf);
        draw_text(tx, div_y + 4, tbuf, BLACK);
        draw_bt_status(tx - 15, div_y + 4, BLACK);
    }
}


static __attribute__((noinline)) void face_week_vert(void)
{
    char tbuf[40], vbuf[16];
    int rx = ui_w - 58;
    int lw = rx - 6;
    int rw = ui_w - rx - 4;
    int cell = lw / 7;

    if(cell < 1) cell = 1;
    select_font(0);
    sprintf(tbuf, "Tháng %d / %d", month + 1, year);
    draw_text(4, 2, tbuf, BLACK);

    draw_month_grid(4, cell, 17, 33, 9, 5, ui_h - 18);

    sprintf(tbuf, "Âm: %d/%d · %d°C", l_date + 1, (l_month & 0x7f) + 1, tempreture);
    draw_text(4, ui_h - 16, tbuf, BLACK);

    draw_vline(rx - 3, 2, ui_h - 3, BLACK);

    select_font(4);
    sprintf(tbuf, "%02d", hour);
    draw_center_box(rx, rw, 5, tbuf, BLACK);

    draw_box(rx + 8, 30, ui_w - 12, 33, BLACK);

    sprintf(tbuf, "%02d", minute);
    draw_center_box(rx, rw, 39, tbuf, BLACK);

    select_font(0);
    fmt_volt(vbuf);
    draw_center_box(rx, rw, 68, vbuf, BLACK);
    draw_bt_status(rx + 6, 84, BLACK);
    draw_batt_icon(rx + 26, 91, batt_pct);
}


static __attribute__((noinline)) void face_pet(void)
{
    char tbuf[48], vbuf[16];
    int left_end = ui_w - 54;

    select_font(1);
    fmt_clock_str(tbuf);
    draw_text(4, 2, tbuf, BLACK);

    select_font(0);
    draw_batt_icon(ui_w - 22, 6, batt_pct);
    sprintf(tbuf, "%d°C", tempreture);
    draw_text(ui_w - 4 - text_width(tbuf), 19, tbuf, BLACK);
    draw_bt_status(ui_w - 16, 35, BLACK);

    draw_hline(57, 6, left_end - 2, BLACK);
    draw_bitmap_mono(ui_w - 50, ui_h - 42, 48, 40, bmp_pet_48x40, BLACK);

    if(ev_day){
        int dd = ev_day - day_serial(year, month + 1, date + 1);
        sprintf(tbuf, "Còn %d ngày", dd >= 0 ? dd : -dd);
        draw_round_box(6, 61, 14 + text_width(tbuf), 75, BLACK);
        draw_text(10, 61, tbuf, WHITE);
    }else{
        int bw = 16 + text_width("Ngày mới vui vẻ!");
        draw_round_rect(6, 61, bw, 75, BLACK);
        draw_text(11, 61, "Ngày mới vui vẻ!", BLACK);
    }

    sprintf(tbuf, "%s, %d/%d/%d", wday_vn[wday], date + 1, month + 1, year);
    draw_text(6, 77, tbuf, BLACK);

    fmt_volt(vbuf);
    sprintf(tbuf, "Âm %d/%d · %s", l_date + 1, (l_month & 0x7f) + 1, vbuf);
    draw_text(6, 90, tbuf, BLACK);
}


static const char *nth_str(const char *list, int idx)
{
    while(idx > 0){
        while(*list++) ;
        idx--;
    }
    return list;
}

/* Face 14 (and auto-shown on reset when cal_minute < 0): Setup guide & Can Chi info */
static __attribute__((noinline)) void face_setup(void)
{
    static const char can_list[] = "Canh\0Tân\0Nhâm\0Quý\0Giáp\0Ất\0Bính\0Đinh\0Mậu\0Kỷ";
    static const char chi_list[] = "Thân\0Dậu\0Tuất\0Hợi\0Tý\0Sửu\0Dần\0Mão\0Thìn\0Tỵ\0Ngọ\0Mùi";
    char tbuf[48], vbuf[16];

    fmt_volt(vbuf);
    draw_hdr_bar((cal_minute < 0) ? "SETUP ĐỒNG HỒ" : "CAN CHI & INFO", vbuf);
    draw_round_rect(6, 20, ui_w - 7, ui_h - 4, BLACK);
    if(cal_minute < 0){
        draw_text(11, 24, "1. Mở app EPD Clock M3", BLACK);
        sprintf(tbuf, "2. BLE: DLG-CLOCK-%s", bt_id ? bt_id : "");
        if(text_width(tbuf) > ui_w - 22)
            sprintf(tbuf, "2. DLG-CLOCK-%s", bt_id ? bt_id : "");
        draw_text(11, 41, tbuf, BLACK);
        sprintf(tbuf, "3. Tự đồng bộ (%d mặt)", FACE_COUNT);
        draw_text(11, 58, tbuf, BLACK);
        sprintf(tbuf, "Pin %s · %d°C · Chờ app...", vbuf, tempreture);
        draw_center((ui_h < 120) ? 79 : 84, tbuf, BLACK);
    }else{
        int rstep = (ui_h < 120) ? 18 : 20;
        int ry0 = (ui_h < 120) ? 24 : 26;
        sprintf(tbuf, "Năm %s %s (%d)", nth_str(can_list, year % 10), nth_str(chi_list, year % 12), year);
        draw_center(ry0, tbuf, BLACK);
        sprintf(tbuf, "Giờ %s · %02d:%02d · %d°C", nth_str(chi_list, (((hour + 1) / 2) + 4) % 12), hour, minute, tempreture);
        draw_center(ry0 + rstep, tbuf, BLACK);
        fmt_lunar(vbuf);
        sprintf(tbuf, "Dương %d/%d · Âm %s", date + 1, month + 1, vbuf);
        draw_center(ry0 + rstep * 2, tbuf, BLACK);
        sprintf(tbuf, "DLG-CLOCK-%s · %ds", bt_id ? bt_id : "", clock_fixup_value >> 12);
        draw_center(ry0 + rstep * 3, tbuf, BLACK);
    }
}


/*
 * EPD wait timer: the panel refresh is asynchronous. Sleep is disabled
 * while the panel is busy and re-enabled once the refresh completes.
 * A bounded timeout and queued pending draw prevent hung busy pins or
 * back-to-back writes from resetting the EPD mid-refresh.
 */
static timer_hnd epd_wait_hnd = EASY_TIMER_INVALID_TIMER;
static u8 epd_wait_ticks = 0;
static u8 epd_last_mode = UPDATE_FULL;
static int pending_draw_flags = -1;

u8 anim_active = 0;
static u8 anim_rx_buf[2800];
static int anim_rx_len = 0;
static u8 anim_pending = 0;
static u8 anim_pending_flags = 0;
static timer_hnd anim_timer_hnd = EASY_TIMER_INVALID_TIMER;

static void anim_decode_rle(const u8 *src, int src_len, int keyframe)
{
    int s = 0;
    int d = 0;

    while(s < src_len && d < fb_bytes){
        u8 c = src[s++];
        if(c & 0x80){
            int cnt = (c & 0x7f) + 2;
            u8 val;
            if(s >= src_len)
                break;
            val = src[s++];
            if(d + cnt > fb_bytes)
                cnt = fb_bytes - d;
            if(keyframe){
                memset(fb_bw + d, val, cnt);
            }else if(val){
                for(int k=0; k<cnt; k++)
                    fb_bw[d + k] ^= val;
            }
            d += cnt;
        }else{
            int cnt = c + 1;
            if(s + cnt > src_len)
                cnt = src_len - s;
            if(d + cnt > fb_bytes)
                cnt = fb_bytes - d;
            if(keyframe){
                memcpy(fb_bw + d, src + s, cnt);
            }else{
                for(int k=0; k<cnt; k++)
                    fb_bw[d + k] ^= src[s + k];
            }
            s += cnt;
            d += cnt;
        }
    }
}

static void anim_flush(void)
{
    epd_window(0, 0, scr_w-1, scr_h-1);
    epd_update_mode((anim_pending_flags & 0x08) ? UPDATE_FAST : UPDATE_ANIM);
    epd_screen_update();
    epd_update();
    anim_pending = 0;
    anim_pending_flags = 0;
}

static void anim_timer_cb(void)
{
    anim_timer_hnd = EASY_TIMER_INVALID_TIMER;
    if(!anim_active || !anim_pending)
        return;
    if(epd_busy()){
        anim_timer_hnd = app_easy_timer(1, anim_timer_cb);
        return;
    }
    anim_flush();
}

static void anim_start(void)
{
    if(anim_active)
        return;
    if(epd_refreshing){
        if(epd_wait_hnd != EASY_TIMER_INVALID_TIMER){
            app_easy_timer_cancel(epd_wait_hnd);
            epd_wait_hnd = EASY_TIMER_INVALID_TIMER;
        }
        epd_refreshing = 0;
        pending_draw_flags = -1;
        for(int w=0; w<40 && epd_busy(); w++)
            delay_ms(5);
    }else{
        epd_hw_open();
        epd_init();
    }

    img_valid = 0;
    memset(fb_bw, 0xff, fb_bytes);
    memset(fb_rr, (scr_mode&EPD_BWR)? 0x00 : 0xff, fb_bytes);
    epd_window(0, 0, scr_w-1, scr_h-1);
    epd_update_mode(UPDATE_FAST);
    epd_screen_update();
    epd_update();

    anim_active = 1;
    anim_rx_len = 0;
    anim_pending = 0;
    arch_set_sleep_mode(ARCH_SLEEP_OFF);
}

void anim_stop(int redraw)
{
    if(!anim_active)
        return;
    anim_active = 0;
    anim_pending = 0;
    anim_rx_len = 0;
    if(anim_timer_hnd != EASY_TIMER_INVALID_TIMER){
        app_easy_timer_cancel(anim_timer_hnd);
        anim_timer_hnd = EASY_TIMER_INVALID_TIMER;
    }
    for(int w=0; w<40 && epd_busy(); w++)
        delay_ms(5);
    if(!epd_busy())
        epd_cmd1(0x10, 0x01);
    epd_power(0);
    epd_hw_close();
    arch_set_sleep_mode(ARCH_EXT_SLEEP_ON);
    if(nv_dirty)
        clock_nv_save();
    if(redraw)
        clock_draw(DRAW_BT|UPDATE_FAST);
}

static void epd_wait_timer(void)
{
    if(epd_busy() && ++epd_wait_ticks<38){
        epd_wait_hnd = app_easy_timer(40, epd_wait_timer);
    }else{
        int next_flags = pending_draw_flags;
        pending_draw_flags = -1;
        epd_wait_hnd = EASY_TIMER_INVALID_TIMER;
        epd_refreshing = 0;
        epd_wait_ticks = 0;

        if(!epd_busy()){
            if(epd_last_mode==UPDATE_FULL){
                int t = epd_temp();
                if(t>-15 && t<75)
                    tempreture = t;
            }
            epd_cmd1(0x10, 0x01);
        }
        epd_power(0);
        epd_hw_close();
        arch_set_sleep_mode(ARCH_EXT_SLEEP_ON);

        if(nv_dirty)
            clock_nv_save();
        if(next_flags>=0)
            clock_draw(next_flags);
    }
}


int clock_quiet(void)
{
    if(sleep_begin<0 || sleep_end<0)
        return 0;
    if(sleep_begin==sleep_end)
        return 0;
    if(sleep_begin<sleep_end)
        return (hour>=sleep_begin && hour<sleep_end);
    return (hour>=sleep_begin || hour<sleep_end);
}


void clock_draw(int flags)
{
    int mode = flags&3;

    if(ota_state || anim_active)
        return;

    if(epd_refreshing){
        if(pending_draw_flags<0 || mode<(pending_draw_flags&3))
            pending_draw_flags = flags;
        return;
    }

    if(clock_face==2){
        if(!img_load()){
            fb_clear();
            select_font(0);
            draw_center(38, "Chưa có ảnh", BLACK);
            draw_center(58, "Gửi ảnh qua BLE", BLACK);
        }
    }else{
        static void (* const face_tbl[FACE_COUNT])(void) = {
            face_clock, face_calendar, NULL, face_event,
            face_dashboard, face_minimal, face_notes, face_timer,
            face_progress, face_world, face_analog, face_horse,
            face_week_vert, face_pet, face_setup,
        };
        fb_clear();
        img_valid = 0;

        if(clock_face == 0 && cal_minute < 0)
            face_setup();
        else if((unsigned)clock_face < FACE_COUNT && face_tbl[clock_face])
            face_tbl[clock_face]();
        else
            face_clock();
    }

    epd_refreshing = 1;
    epd_wait_ticks = 0;
    epd_last_mode = (u8)mode;
    epd_kick(mode);

    arch_set_sleep_mode(ARCH_SLEEP_OFF);
    epd_wait_hnd = app_easy_timer(40, epd_wait_timer);
}


/****************************************************************************************/


void user_svc1_ctrl_wr_ind_handler(ke_msg_id_t const msgid,
                                  struct custs1_val_write_ind const *param,
                                  ke_task_id_t const dest_id,
                                  ke_task_id_t const src_id)
{
    printk("Control Point: %02x\n", param->value[0]);
}


static u16 ota_total_bytes = 0;
static u16 ota_rx_bytes = 0;
static u8  ota_last_step = 0;

static __attribute__((noinline)) void ota_draw_screen(int pct, int done_bytes, int total_bytes, int mode)
{
    char tbuf[48], rbuf[16];
    int done_kb, total_kb, w;

    if(epd_refreshing){
        if(epd_wait_hnd != EASY_TIMER_INVALID_TIMER){
            app_easy_timer_cancel(epd_wait_hnd);
            epd_wait_hnd = EASY_TIMER_INVALID_TIMER;
        }
        epd_refreshing = 0;
        pending_draw_flags = -1;
    }
    for(w = 0; w < 80 && epd_busy(); w++)
        delay_ms(5);

    if(pct < 0) pct = 0;
    if(pct > 100) pct = 100;
    done_kb = (done_bytes + 512) / 1024;
    total_kb = (total_bytes + 512) / 1024;
    if(total_kb < 1) total_kb = 1;
    if(done_kb > total_kb) done_kb = total_kb;

    fb_clear();
    sprintf(rbuf, "BLE · %d%%", pct);
    draw_hdr_bar("CẬP NHẬT OTA", rbuf);
    draw_round_rect(8, 22, ui_w - 9, ui_h - 6, BLACK);

    if(pct <= 0){
        draw_center(30, "Đang xóa flash...", BLACK);
        sprintf(tbuf, "0 / %d KB · Bắt đầu nạp", total_kb);
    }else if(pct < 100){
        sprintf(tbuf, "Đang nạp: %d%%", pct);
        draw_center(30, tbuf, BLACK);
        sprintf(tbuf, "%d / %d KB · Không tắt nguồn", done_kb, total_kb);
    }else{
        draw_center(30, "Nạp xong! Khởi động lại...", BLACK);
        sprintf(tbuf, "%d / %d KB · Hoàn tất!", total_kb, total_kb);
    }
    draw_center(49, tbuf, BLACK);
    draw_progress_bar(24, 72, ui_w - 48, 10, pct, 100);

    epd_kick(mode);
}


/*
 * Long value write handler (0xFF01).
 *
 *  0x8F  factory reset  [1..2] = 'R','T' (0x52,0x54)
 *  0x90  toggle 24h / 12h                       (no payload)
 *  0x91  set clock (unchanged web format)
 *  0x92  clock calibration [1..2] = diff seconds (LE)
 *  0x93  set face       [1] = 0..9
 *  0x94  next face
 *  0x95  quick refresh
 *  0x96  sleep schedule [1] = start hour, [2] = end hour, 0xFF = off
 *  0x97  set event      [1..2] = year LE, [3] = month, [4] = day, [5..] = title
 *  0x98  append note    [1..] = UTF-8 text
 *  0x99  clear note
 *  0x9A  image chunk    [1] = plane (0=BW,1=RED), [2..3] = offset LE, [4..] = data
 *  0x9B  image commit   (save + show face 2 without full flash)
 *  0x9C  timer          [1] = 0 stop, 1 start [2..3] mins LE, 2 pause/resume
 *  0x9D  2nd timezone   [1..2] = offset mins i16 LE, [3..] = optional label
 *  0x9E  anim control   [1] = 1 start stream, 0 stop stream
 *  0x9F  anim frame     [1] = flags (bit0=START, bit1=COMMIT, bit2=KEYFRAME, bit3=CLEAN), [2..] = PackBits RLE
 *  >=0xA0 OTA
 */
void user_svc1_long_val_wr_ind_handler(ke_msg_id_t const msgid,
                                      struct custs1_val_write_ind const *param,
                                      ke_task_id_t const dest_id,
                                      ke_task_id_t const src_id)
{
    uint8_t *v = (uint8_t*)param->value;
    int len = param->length;

    int draw_mode = -1, need_save = 0, need_push = 0;

    if(((v[0] >= 0x90 && v[0] <= 0x9d) || v[0] == 0x8f) && anim_active)
        anim_stop(0);

    switch(v[0]){
    case 0x8f:
        if(len >= 3 && v[1] == 0x52 && v[2] == 0x54){
            if(epd_refreshing){
                if(epd_wait_hnd != EASY_TIMER_INVALID_TIMER){
                    app_easy_timer_cancel(epd_wait_hnd);
                    epd_wait_hnd = EASY_TIMER_INVALID_TIMER;
                }
                epd_refreshing = 0;
                epd_wait_ticks = 0;
                pending_draw_flags = -1;
                for(int w = 0; w < 80 && epd_busy(); w++)
                    delay_ms(5);
                if(!epd_busy())
                    epd_cmd1(0x10, 0x01);
                epd_power(0);
                epd_hw_close();
            }

            fspi_init();
            sf_sector_erase(ERASE_4K, NV_ADDR, 1);
            sf_sector_erase(ERASE_4K, IMG_ADDR + 0x0000, 1);
            sf_sector_erase(ERASE_4K, IMG_ADDR + 0x1000, 1);
            sf_sector_erase(ERASE_4K, IMG_ADDR + 0x2000, 1);
            sf_sector_erase(ERASE_4K, IMG_ADDR + 0x3000, 1);
            fspi_exit();

            nv_seq = 0;
            nv_next_slot = 0;
            nv_dirty = 0;
            img_valid = 0;
            clock_img_rx = 0;

            year = 2025; month = 0; date = 0; wday = 3;
            l_year = 4; l_month = 11; l_date = 1;
            hour = 0; minute = 0; second = 0;
            cal_minute = -1;
            h24_format = 1;
            clock_face = 0;
            sleep_begin = -1;
            sleep_end = -1;
            ev_text[0] = 0;
            ev_day = 0;
            note_text[0] = 0;
            timer_total = 0;
            timer_rem = 0;
            timer_state = 0;
            tz2_offset_min = 120;
            memcpy(tz2_label, "TOKYO", 6);
            app_clock_reset_state();

            if(!(scr_mode & EPD_BWR))
                memset(fb_rr, 0xff, fb_bytes);
            draw_mode = UPDATE_FULL;
            need_push = 1;
        }
        break;

    case 0x90:
        h24_format = !h24_format;
        need_save = 1;
        draw_mode = UPDATE_FLY;
        break;

    case 0x91:
    {
        int was_setup = (cal_minute < 0);
        clock_set(v);
        need_save = 1;
        draw_mode = was_setup ? UPDATE_FAST : UPDATE_FLY;
        clock_print();
        need_push = 1;
    } break;

    case 0x92:
    {
        int diff_sec;
        diff_sec  = v[1] | (v[2]<<8);
        diff_sec  = (int16_t)diff_sec;
        printk("Calibration: %d\n", diff_sec);
        clock_fixup_set(diff_sec, cal_minute);
        cal_minute = 0;
        need_save = 1;
        need_push = 1;
    } break;

    case 0x93:
        clock_face = (v[1] < FACE_COUNT)? v[1] : (v[1] % FACE_COUNT);
        clock_img_rx = 0;
        need_save = 1;
        draw_mode = UPDATE_FAST;
        need_push = 1;
        break;

    case 0x94:
        clock_face = (clock_face+1)%FACE_COUNT;
        clock_img_rx = 0;
        need_save = 1;
        draw_mode = UPDATE_FAST;
        need_push = 1;
        break;

    case 0x95:
        draw_mode = UPDATE_FAST;
        break;

    case 0x96:
        if(v[1]==0xff || v[2]==0xff || v[1]>23 || v[2]>23){
            sleep_begin = -1;
            sleep_end = -1;
        }else{
            sleep_begin = v[1];
            sleep_end = v[2];
        }
        need_save = 1;
        draw_mode = UPDATE_FLY;
        break;

    case 0x97:
    {
        int prev_face = clock_face;
        int y = v[1] | (v[2]<<8);
        int m = v[3];
        int d = v[4];
        int n = len-5;

        if(y>=2000 && m>=1 && m<=12 && d>=1 && d<=31)
            ev_day = day_serial(y, m, d);

        if(n<0) n = 0;
        if(n>(int)sizeof(ev_text)-1) n = sizeof(ev_text)-1;
        if(n>0) memcpy(ev_text, v+5, n);
        ev_text[n] = 0;

        clock_face = 3;
        need_save = 1;
        draw_mode = (prev_face != clock_face)? UPDATE_FAST : UPDATE_FLY;
        need_push = 1;
    } break;

    case 0x98:
    {
        int cur = strlen(note_text);
        int n = len-1;

        if(n<0) n = 0;
        if(n>(int)sizeof(note_text)-1-cur) n = sizeof(note_text)-1-cur;
        if(n>0){
            memcpy(note_text+cur, v+1, n);
            note_text[cur+n] = 0;
        }
        if(clock_face==3 || clock_face==6)
            draw_mode = UPDATE_FLY;
    } break;

    case 0x99:
        note_text[0] = 0;
        if(clock_face==3 || clock_face==6)
            draw_mode = UPDATE_FLY;
        break;

    case 0x9a:
    {
        int plane = v[1];
        int off = v[2] | (v[3]<<8);
        int n = len-4;

        if(n<0) n = 0;
        if(plane<2 && off>=0 && n>0 && off+n<=fb_bytes){
            if(plane==0 || (scr_mode&EPD_BWR))
                memcpy((plane? fb_rr : fb_bw)+off, v+4, n);
            clock_img_rx = 3;
            img_valid = 0;
        }
    } break;

    case 0x9b:
        clock_img_rx = 0;
        img_save();
        clock_face = 2;
        need_save = 1;
        draw_mode = UPDATE_FLY;
        need_push = 1;
        break;

    case 0x9c:
    {
        int prev_face = clock_face;
        int sub = (len>=2)? v[1] : 0;
        if(sub==1 && len>=4){
            int mins = v[2] | (v[3]<<8);
            if(mins<1) mins = 1;
            if(mins>999) mins = 999;
            timer_total = (u16)mins;
            timer_rem = (u16)mins;
            timer_state = 1;
            clock_face = 7;
        }else if(sub==2){
            if(timer_state==1) timer_state = 2;
            else if(timer_state==2 && timer_rem>0) timer_state = 1;
        }else{
            timer_total = 0;
            timer_rem = 0;
            timer_state = 0;
        }
        if(clock_face==7)
            draw_mode = (prev_face != clock_face)? UPDATE_FAST : UPDATE_FLY;
        need_push = 1;
    } break;

    case 0x9d:
    {
        int prev_face = clock_face;
        if(len>=3){
            int16_t off = (int16_t)(v[1] | (v[2]<<8));
            if(off>=-840 && off<=840)
                tz2_offset_min = off;
            if(len>3){
                int n = len-3;
                if(n>(int)sizeof(tz2_label)-1) n = sizeof(tz2_label)-1;
                memcpy(tz2_label, v+3, n);
                tz2_label[n] = 0;
            }
        }
        clock_face = 9;
        need_save = 1;
        draw_mode = (prev_face != clock_face)? UPDATE_FAST : UPDATE_FLY;
        need_push = 1;
    } break;

    case 0x9e:
        if(len>=2 && v[1]==1)
            anim_start();
        else
            anim_stop(1);
        break;

    case 0x9f:
    {
        u8 fl = (len>=2)? v[1] : 0;
        int n = len-2;

        if(!anim_active)
            anim_start();
        if(fl & 0x01)
            anim_rx_len = 0;
        if(n>0 && anim_rx_len + n <= (int)sizeof(anim_rx_buf)){
            memcpy(anim_rx_buf + anim_rx_len, v + 2, n);
            anim_rx_len += n;
        }
        if(fl & 0x02){
            anim_decode_rle(anim_rx_buf, anim_rx_len, (fl & 0x04) != 0);
            anim_rx_len = 0;
            if(fl & 0x08)
                anim_pending_flags |= 0x08;
            if(!epd_busy()){
                anim_flush();
            }else{
                anim_pending = 1;
                if(anim_timer_hnd == EASY_TIMER_INVALID_TIMER)
                    anim_timer_hnd = app_easy_timer(1, anim_timer_cb);
            }
        }
    } break;

    default:
        if(v[0] >= 0xa0){
            if(v[0] == 0xa0 && len >= 4){
                if(anim_active)
                    anim_stop(0);
                ota_total_bytes = (u16)(v[2] | (v[3] << 8));
                ota_rx_bytes = 0;
                ota_last_step = 0;
                ota_draw_screen(0, 0, ota_total_bytes, UPDATE_FAST);
            }else if(v[0] == 0xa4 && ota_state){
                fspi_exit();
                ota_draw_screen(100, ota_total_bytes, ota_total_bytes, UPDATE_FLY);
                for(int w = 0; w < 90 && epd_busy(); w++)
                    delay_ms(5);
                epd_cmd1(0x10, 0x01);
                epd_power(0);
                epd_hw_close();
                if(cal_minute >= 0)
                    clock_nv_write();
            }
            ota_handle((u8*)v);
            if(v[0] == 0xa3 && ota_total_bytes > 0){
                int next_rx = (int)ota_rx_bytes + 256;
                int pct, step;
                if(next_rx > (int)ota_total_bytes)
                    next_rx = ota_total_bytes;
                ota_rx_bytes = (u16)next_rx;
                pct = (next_rx * 100) / ota_total_bytes;
                if(pct > 99) pct = 99;
                step = pct / 20;
                if(step > ota_last_step && step <= 4){
                    ota_last_step = (u8)step;
                    fspi_exit();
                    ota_draw_screen(pct, ota_rx_bytes, ota_total_bytes, UPDATE_FLY);
                    fspi_init();
                }
            }
        }
        break;
    }

    if(need_save)
        clock_nv_save();
    if(draw_mode >= 0)
        clock_draw(DRAW_BT | draw_mode);
    if(need_push && app_connection_idx != -1)
        clock_push();
}


void user_svc1_long_val_att_info_req_handler(ke_msg_id_t const msgid,
                                            struct custs1_att_info_req const *param,
                                            ke_task_id_t const dest_id,
                                            ke_task_id_t const src_id)
{
    struct custs1_att_info_rsp *rsp = KE_MSG_ALLOC(CUSTS1_ATT_INFO_RSP,
                                                   src_id,
                                                   dest_id,
                                                   custs1_att_info_rsp);
    rsp->conidx  = app_env[param->conidx].conidx;
    rsp->att_idx = param->att_idx;
    rsp->length  = 0;
    rsp->status  = ATT_ERR_NO_ERROR;

    KE_MSG_SEND(rsp);
}

void user_svc1_rest_att_info_req_handler(ke_msg_id_t const msgid,
                                            struct custs1_att_info_req const *param,
                                            ke_task_id_t const dest_id,
                                            ke_task_id_t const src_id)
{
    struct custs1_att_info_rsp *rsp = KE_MSG_ALLOC(CUSTS1_ATT_INFO_RSP,
                                                   src_id,
                                                   dest_id,
                                                   custs1_att_info_rsp);
    rsp->conidx  = app_env[param->conidx].conidx;
    rsp->att_idx = param->att_idx;
    rsp->length  = 0;
    rsp->status  = ATT_ERR_WRITE_NOT_PERMITTED;

    KE_MSG_SEND(rsp);
}
