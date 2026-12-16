/* Keyboard policy shared independently of either BLE controller. */
#ifndef CH32FUN_KEYBOARD_H
#define CH32FUN_KEYBOARD_H
#include <stdint.h>
#include <string.h>
#include "keyboard_report.h"

#if defined(CH570_CH572) && MCU_PACKAGE == 0
#define KEY_CHIP "CH570D"
#define KEY_NAME "CH32fun 570D"
#define KEY_STATE " chip=CH570"
#elif defined(CH570_CH572)
#define KEY_CHIP "CH572"
#define KEY_NAME "CH32fun 572K"
#define KEY_STATE " chip=CH572"
#else
#define KEY_CHIP "CH592F"
#define KEY_NAME "CH32fun Open"
#define KEY_STATE ""
#endif
_Static_assert(sizeof(KEY_NAME)==13,"expected 12 octets in the GAP name");

typedef struct {
    uint8_t ready, released, sample, count, sent;
} KeyButton;

// Require an idle button after subscription, re-encryption or resume.
// Retry an unaccepted transition. No periodic key generation.
static inline int key_sample(KeyButton *k, int ready, int pressed, uint8_t report[8])
{
    if (!ready) {
        memset(k,0,sizeof *k);
        return 0;
    }
    pressed=!!pressed;
    if (!k->ready || pressed!=k->sample) {
        k->ready=1;
        k->count=1;
        k->sample=pressed;
        return 0;
    }
    if (k->count<3) ++k->count;
    if (k->count<3) return 0;
    if (!pressed) k->released=1;
    if (!k->released || k->sent==pressed) return 0;
    memset(report,0,8);
    if (pressed) report[2]=0x04;  // physical key, usage A
    return 1;
}

typedef struct {
    uint8_t waiting, digits;
    uint32_t value;
} KeyEntry;

static inline void key_clear(KeyEntry *e)
{
    volatile uint8_t *p=(volatile uint8_t *)e;
    for (unsigned i=0;i<sizeof *e;++i) p[i]=0;
}

// Accept six decimal digits followed by LF from the local pairing console.
// Neither keyboard events nor diagnostic commands share this input.
static inline int key_digit(KeyEntry *e,unsigned char c)
{
    if (!e->waiting) return 0;
    if (c=='\n' && e->digits==6) {
        e->waiting=0;
        return 1;
    }
    if (c<'0' || c>'9' || e->digits==6) {
        key_clear(e);
        return -1;
    }
    ++e->digits;
    e->value=e->value*10+c-'0';
    return 0;
}
#endif
