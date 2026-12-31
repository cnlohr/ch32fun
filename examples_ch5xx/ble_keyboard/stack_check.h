/* CH572 has 12 KiB for RAM code, data and the stack combined. The demo
 * uses a single downward-growing stack and no heap. Estimate the smallest
 * unused gap by marking free words before starting the radio or P-256.
 * Untouched stack slots can make this optimistic. Never print stack data. */
#ifdef CH570_CH572
extern unsigned char _end[];
static uintptr_t stack_limit;

static void stack_init(void)
{
    uintptr_t sp;
    __asm__ volatile ("mv %0, sp" : "=r"(sp) :: "memory");
    stack_limit=sp-128;
    for (uintptr_t p=(uintptr_t)_end;p<stack_limit;p+=4)
        *(volatile uint32_t *)p=0xa563c91fu;
}
static void stack_report(void)
{
    uintptr_t p=(uintptr_t)_end;
    while (p<stack_limit && *(volatile uint32_t *)p==0xa563c91fu) p+=4;
    printf("open stack margin bytes=%u\n",(unsigned)(p-(uintptr_t)_end));
}
#else
static void stack_init(void) {}
static void stack_report(void) {}
#endif
