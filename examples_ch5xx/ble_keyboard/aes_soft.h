/* AES-128 encryption for the CH570D keyboard. FIPS 197, sections 5.1–5.2.
 * Each word is one bit plane. Compute the S-box for the state and the
 * current round key together, without secret-indexed memory accesses.
 * Needs byte from crypto.h. This is experimental firmware. */
#ifndef KEYBOARD_AES_SOFT_H
#define KEYBOARD_AES_SOFT_H

// On CH570D executing a whole round from flash misses the radio deadline.
#ifdef __HIGH_CODE
#define AES_RAM __HIGH_CODE
#else
#define AES_RAM
#endif

typedef struct { uint32_t x0,x1,x2,x3; } AesNibble;

// GF(16) in the polynomial basis t^4 + t + 1. Each bit is a separate lane.
static AES_RAM AesNibble aes_mul4(const AesNibble *a,const AesNibble *b)
{
    uint32_t p0=a->x0&b->x0;
    uint32_t p1=(a->x0&b->x1)^(a->x1&b->x0);
    uint32_t p2=(a->x0&b->x2)^(a->x1&b->x1)^(a->x2&b->x0);
    uint32_t p3=(a->x0&b->x3)^(a->x1&b->x2)^(a->x2&b->x1)^(a->x3&b->x0);
    uint32_t p4=(a->x1&b->x3)^(a->x2&b->x2)^(a->x3&b->x1);
    uint32_t p5=(a->x2&b->x3)^(a->x3&b->x2);
    uint32_t p6=a->x3&b->x3;
    return (AesNibble){p0^p4,p1^p4^p5,p2^p5^p6,p3^p6};
}

static inline AesNibble aes_square4(AesNibble a)
{
    return (AesNibble){a.x0^a.x2,a.x2,a.x1^a.x3,a.x3};
}

static AES_RAM void aes_sub_bytes(uint32_t q[8])
{
    // Work in GF(16)[z] / (z^2 + z + 0xe). The AES polynomial's
    // generator x maps to 9 + 3z. Convert each input to a + b*z.
    AesNibble a={q[0]^q[1]^q[6], q[2]^q[3]^q[6]^q[7],
                 q[2]^q[4]^q[7], q[1]^q[2]^q[6]^q[7]};
    AesNibble b={q[1]^q[2]^q[3]^q[5]^q[7], q[1]^q[4]^q[5]^q[6],
                 q[2]^q[3], q[5]^q[7]};
    // The norm a^2 + ab + 0xe*b^2 lies in GF(16). Raising it to
    // power 14 inverts nonzero elements and leaves zero at zero.
    AesNibble ab=aes_mul4(&a,&b), aa=aes_square4(a);
    AesNibble n={aa.x0^ab.x0^b.x1^b.x2, aa.x1^ab.x1^b.x0,
                 aa.x2^ab.x2^b.x0^b.x1^b.x3, aa.x3^ab.x3^b.x0^b.x1};
    AesNibble n2=aes_square4(n);
    AesNibble n3=aes_mul4(&n2,&n);
    AesNibble n12=aes_square4(aes_square4(n3));
    AesNibble inv=aes_mul4(&n2,&n12);
    AesNibble r=aes_mul4(&(AesNibble){a.x0^b.x0,a.x1^b.x1,a.x2^b.x2,a.x3^b.x3},&inv);
    AesNibble s=aes_mul4(&b,&inv);
    // Inverse basis change combined with the AES affine map and XOR 0x63.
    q[0]=~(r.x0^r.x1^s.x1^s.x2);
    q[1]=~(r.x0^s.x3);
    q[2]=r.x0^r.x1^r.x2^s.x0^s.x1;
    q[3]=r.x0^r.x1;
    q[4]=r.x0^r.x2^r.x3^s.x0^s.x3;
    q[5]=~(r.x1^r.x2^r.x3^s.x3);
    q[6]=~(s.x0^s.x1^s.x3);
    q[7]=r.x1^r.x2^s.x3;
}

// Transpose four 8x8 matrices in parallel. The operation is its own inverse.
static AES_RAM void aes_transpose(uint32_t q[8])
{
    for (unsigned d=1;d<=4;d*=2) {
        uint32_t mask=d==1 ? 0x55555555u : d==2 ? 0x33333333u : 0x0f0f0f0fu;
        for (unsigned i=0;i<8;++i) if (!(i&d)) {
            uint32_t t=((q[i]>>d)^q[i+d]) & mask;
            q[i]^=t<<d;
            q[i+d]^=t;
        }
    }
}

static inline uint32_t aes_row(const byte *p)
{
    return p[0]|((uint32_t)p[4]<<8)|((uint32_t)p[8]<<16)|((uint32_t)p[12]<<24);
}

static AES_RAM void aes128(const byte *key,const byte *in,byte *out)
{
    uint32_t q[8],k[8],d[8];
    for (unsigned i=0;i<4;++i) {
        q[i]=aes_row(in+i);
        q[i+4]=aes_row(key+i);
    }
    aes_transpose(q);
    // In each byte of a plane, bits 0–3 hold the four state rows of
    // one column and bits 4–7 hold the corresponding four key rows.
    for (unsigned i=0;i<8;++i) {
        k[i]=(q[i]>>4)&0x0f0f0f0fu;
        q[i]^=k[i];
    }
    uint32_t rc=1;
    for (unsigned round=1;round<=10;++round) {
        aes_sub_bytes(q);
        for (unsigned i=0;i<8;++i) {
            uint32_t x=q[i],last=x>>28;
            // RotWord, Rcon and prefix XOR across the four key columns.
            k[i]^=(last>>1)^((last&1)<<3)^((rc>>i)&1);
            k[i]^=k[i]<<8;
            k[i]^=k[i]<<16;
            // ShiftRows rotates each row by its row index in bytes.
            uint32_t a=(x&0x01010101u)|(((x>>8)|(x<<24))&0x02020202u)
                      |(((x>>16)|(x<<16))&0x04040404u)|(((x>>24)|(x<<8))&0x08080808u);
            q[i]=a^k[i]^(k[i]<<4);
            if (round!=10) {
                // MixColumns adds the column parity and 2*(row XOR next).
                d[i]=a^((a>>1)&0x07070707u)^((a&0x01010101u)<<3);
                q[i]^=d[i]^((d[i]>>2)&0x03030303u)^((d[i]&0x03030303u)<<2);
            }
        }
        if (round!=10) {
            // Multiply d by x modulo x^8 + x^4 + x^3 + x + 1.
            q[0]^=d[7]; q[1]^=d[0]^d[7]; q[2]^=d[1]; q[3]^=d[2]^d[7];
            q[4]^=d[3]^d[7]; q[5]^=d[4]; q[6]^=d[5]; q[7]^=d[6];
        }
        rc=(rc<<1)^((0u-(rc>>7))&0x11bu);
    }
    aes_transpose(q);
    for (unsigned i=0;i<4;++i)
        for (unsigned j=0;j<4;++j) out[i+4*j]=(byte)(q[i]>>(8*j));
    for (unsigned i=0;i<8;++i) {
        ((volatile uint32_t *)q)[i]=0;
        ((volatile uint32_t *)k)[i]=0;
        ((volatile uint32_t *)d)[i]=0;
    }
}
#undef AES_RAM
#endif
