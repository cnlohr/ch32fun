/* Fixed ATT MTU 23. Handles remain stable across bonded reconnects. */
#define LE(v) ((byte)(v)),((byte)((v)>>8))
static unsigned le16(const byte *p) { return p[0]+256u*p[1]; }

enum { CHANGED=9, BATTERY=12, BATTERY_CFG=13, HID=19, CONTROL=25, INPUT=27, IN_CFG=28,
       OUTPUT=31, MODE=34, BOOT_INPUT=36, BOOT_CFG=37, BOOT_OUTPUT=39 };
static struct {
    byte changed,battery,report[8],mode,leds,suspended,release_pending;
    KeyButton button;
} profile;

typedef struct { uint16_t uuid; byte len; const byte *data; } Attr;
#define FIXED(uuid,...) {uuid,sizeof((const byte[]){__VA_ARGS__}),(const byte[]){__VA_ARGS__}}
#define SERVICE(u) FIXED(0x2800,LE(u))
#define CHAR(h,prop,u) FIXED(0x2803,prop,LE(h),LE(u))
static const Attr attrs[]={
    {0,0,0},
    SERVICE(0x1800),
    CHAR(3,2,0x2a00), {0x2a00,12,(const byte *)"CH32fun Open"},
    CHAR(5,2,0x2a01), FIXED(0x2a01,0xc1,3),
    SERVICE(0x1801),
    CHAR(8,0x20,0x2a05), {0x2a05,0,0}, {0x2902,1,&profile.changed},
    SERVICE(0x180f),
    CHAR(12,0x12,0x2a19), FIXED(0x2a19,100), {0x2902,1,&profile.battery},
    SERVICE(0x180a),
    CHAR(16,2,0x2a29), {0x2a29,7,(const byte *)"ch32fun"},
    CHAR(18,2,0x2a50), FIXED(0x2a50,1,0xff,0xff,0x92,5,1,0),
    SERVICE(0x1812),
    CHAR(21,2,0x2a4a), FIXED(0x2a4a,0x11,1,0,2),
    CHAR(23,2,0x2a4b), {0x2a4b,sizeof report_map,report_map},
    CHAR(CONTROL,4,0x2a4c), {0x2a4c,0,0},
    CHAR(INPUT,0x12,0x2a4d), {0x2a4d,8,profile.report},
    {0x2902,1,&id.notify}, FIXED(0x2908,1,1),
    CHAR(OUTPUT,14,0x2a4d), {0x2a4d,1,&profile.leds}, FIXED(0x2908,1,2),
    CHAR(MODE,6,0x2a4e), {0x2a4e,1,&profile.mode},
    CHAR(BOOT_INPUT,0x12,0x2a22), {0x2a22,8,profile.report}, {0x2902,1,&id.boot_notify},
    CHAR(BOOT_OUTPUT,14,0x2a32), {0x2a32,1,&profile.leds}
};
_Static_assert(sizeof attrs/sizeof attrs[0]==BOOT_OUTPUT+1,"attribute handles");

static int secure(void)
{
    return encrypted && sm.phase==BONDED && id.bonded && !closed;
}

static int subscribed(void)
{
    return secure() && (profile.mode ? id.notify : id.boot_notify);
}

static int ready(void)
{
    return subscribed() && !profile.suspended;
}

static int cancel_queued_input(void);
static int input_has_room(void);

// A host can suspend and resume between button samples. Clear the readable
// report immediately and require a stable physical release before rearming.
// A press may already be on the air, so send a neutral state once usable again.
static void pause_input(void)
{
    if (cancel_queued_input() || profile.report[2]) profile.release_pending=1;
    memset(profile.report,0,sizeof profile.report);
    memset(&profile.button,0,sizeof profile.button);
}

static void button_sample(int pressed)
{
    byte p[11]={0x1b,profile.mode ? INPUT : BOOT_INPUT,0};
    if (!ready()) return;
    if (profile.release_pending) {
        if (!input_has_room()) return;
        send_sdu(4,p,sizeof p);
        if (closed) return;
        profile.release_pending=0;
        trace(6,1);
    }
    if (!key_sample(&profile.button,1,pressed,p+3) || !input_has_room()) return;
    send_sdu(4,p,sizeof p);
    if (!closed) {
        profile.button.sent=profile.button.sample;
        memcpy(profile.report,p+3,8);
        trace(6,1);
    }
}

static unsigned attr_write(unsigned h,const byte *v,unsigned n)
{
    if (h>=HID && !secure()) return 5;
    if (attrs[h].uuid==0x2902) {
        if (n!=2) return 13;
        if (v[1] || (v[0] && v[0]!=(h==CHANGED ? 2 : 1))) return 0x13;
        if (h==CHANGED) profile.changed=*v;
        else if (h==BATTERY_CFG) profile.battery=*v;
        else {
            byte *enabled=h==IN_CFG ? &id.notify : &id.boot_notify;
            if (*enabled!=*v) {
                if ((h==IN_CFG)==profile.mode) pause_input();
                *enabled=*v;
                persist();
            }
        }
        return 0;
    }
    if (n!=1) return 13;
    switch (h) {
    case MODE:
        if (*v>1) return 0x13;
        if (profile.mode!=*v) pause_input();
        profile.mode=*v;
        break;
    case CONTROL:
        if (*v>1) return 0x13;
        if (!*v && !profile.suspended) pause_input();
        profile.suspended=!*v;
        break;
    case OUTPUT: case BOOT_OUTPUT: profile.leds=*v&31; break;
    default: return 3;
    }
    return 0;
}

static unsigned attr_read(unsigned h,unsigned off,byte *out,unsigned cap,unsigned *size)
{
    const Attr *a=&attrs[h];
    if (h>HID && a->uuid!=0x2803 && !secure()) return 5;
    if (!a->len) return 2;
    unsigned n=a->uuid==0x2902 ? 2 : a->len;
    if (off>n) return 7;
    *size=n-off>cap ? cap : n-off;
    for (unsigned i=0;i<*size;++i)
        out[i]=off+i<a->len ? a->data[off+i] : 0;
    return 0;
}

static unsigned group_end(unsigned h)
{
    while (h<BOOT_OUTPUT && attrs[h+1].uuid!=0x2800) ++h;
    return h;
}

static void att_receive(const byte *p,unsigned n)
{
    if (!n || n>23) return;
    byte op=p[0],out[23]={op+1};
    unsigned h=n>=3 ? le16(p+1) : 0,end=n>=5 ? le16(p+3) : 0;
    unsigned len=1,error=4;
    if (op==2 && n==3 && h>=23) {
        out[1]=23; len=3; error=0;
    } else if (op==4 || op==6 || op==8 || op==16) {
        if ((op==4 && n!=5) || (op==6 && n<7) ||
            ((op==8 || op==16) && n!=7 && n!=21)) goto done;
        if (!h || h>end) { error=1; goto done; }
        unsigned type=n==7 || op==6 ? le16(p+5) : 0;
        if (op==16 && type!=0x2800) { error=16; goto done; }
        if (op!=6) ++len;
        error=10;
        for (unsigned i=h;i<=end && i<=BOOT_OUTPUT;++i) {
            byte row[21]={LE(i)};
            unsigned size=0;
            if (op==4) {
                row[2]=attrs[i].uuid; row[3]=attrs[i].uuid>>8;
                out[1]=1;
                size=4;
            } else if (attrs[i].uuid!=type) continue;
            else if (op==8) {
                unsigned e=attr_read(i,0,row+2,19,&size);
                if (e) { if (error) { h=i; error=e; } break; }
                size+=2;
                if (out[1] && size!=out[1]) break;
                out[1]=size;
            } else {
                if (type!=0x2800) continue;
                row[2]=group_end(i);
                if (op==6) {
                    if (n!=9 || memcmp(p+7,attrs[i].data,2)) continue;
                    size=4;
                } else {
                    memcpy(row+4,attrs[i].data,2);
                    out[1]=size=6;
                }
            }
            if (len+size>23) break;
            memcpy(out+len,row,size); len+=size; error=0;
        }
    } else if (op==10 || op==12 || op==18 || op==0x52) {
        if (!h || h>BOOT_OUTPUT) error=1;
        else if (op==18 || op==0x52)
            error=attr_write(h,p+3,n-3);
        else if (n==(op==10 ? 3u : 5u)) {
            unsigned size=0;
            error=attr_read(h,op==10 ? 0 : end,out+1,22,&size);
            len+=size;
        }
    } else if (op&0x41 || op==0x1e) return;
    else error=6;
done:
    if (op&0x40) return;
    if (error) send_sdu(4,(byte[]){1,op,LE(h),error},5);
    else send_sdu(4,out,len);
}
