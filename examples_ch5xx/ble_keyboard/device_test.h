/* Standalone keyboard loopback. No radio, UART input, or physical NV use. */
#define persist fake_persist
#define assert(test) do { if (!(test)) { printf("error assertion %u\n",__LINE__); stop("test failed"); } } while (0)
#define puts(text) printf("open %s\n",text)
#include "test_link.h"

static uint32_t last_yield,max_gap;
void service_radio(void)
{
    uint32_t now=NOW();
    if (last_yield && now-last_yield>max_gap) max_gap=now-last_yield;
    last_yield=now;
}

int main(void)
{
    SystemInit();
    serial_init();
    stack_init();
    printf("\nopen " KEY_CHIP " test\n");
    crypto_selftest();
    byte data[31]={0},key[16]={0},iv[8]={0};
    seed_rng((byte[32]){1});
    assert(ccm(key,iv,1,1,2,data,27,0));
    uint32_t t=NOW();
    assert(ccm(key,iv,1,1,2,data,27,1));
    unsigned elapsed=(NOW()-t)/60;
    printf("open CCM 27 bytes us=%u\n",elapsed);
    byte sk[32],pk[64];
    t=NOW();
    assert(!p256_gen_keypair(sk,pk));
    printf("open keygen us=%u maximum yield gap us=%u\n",(unsigned)((NOW()-t)/60),(unsigned)(max_gap/60));
    exercise_link();
    stack_report();
    printf("open selftest passed\n");
    for (;;) {}
}
