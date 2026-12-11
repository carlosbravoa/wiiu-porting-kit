/* 64-bit atomic operations for the Wii U. The CPU is 32-bit and devkitPPC has
 * no libatomic, so std::atomic<int64_t/uint64_t/double> leaves these symbols
 * undefined at link time. They are implemented with one global spinlock,
 * which is how libatomic does it on targets without native support. */
#ifdef __WIIU__
#include <coreinit/spinlock.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static OSSpinLock lock;

uint64_t __atomic_load_8(const volatile void *p, int order) {
    (void)order;
    OSUninterruptibleSpinLock_Acquire(&lock);
    uint64_t v = *(const volatile uint64_t *)p;
    OSUninterruptibleSpinLock_Release(&lock);
    return v;
}

void __atomic_store_8(volatile void *p, uint64_t v, int order) {
    (void)order;
    OSUninterruptibleSpinLock_Acquire(&lock);
    *(volatile uint64_t *)p = v;
    OSUninterruptibleSpinLock_Release(&lock);
}

uint64_t __atomic_exchange_8(volatile void *p, uint64_t v, int order) {
    (void)order;
    OSUninterruptibleSpinLock_Acquire(&lock);
    uint64_t old = *(volatile uint64_t *)p;
    *(volatile uint64_t *)p = v;
    OSUninterruptibleSpinLock_Release(&lock);
    return old;
}

bool __atomic_compare_exchange_8(volatile void *p, void *expected, uint64_t desired, bool weak, int success, int failure) {
    (void)weak; (void)success; (void)failure;
    uint64_t want;
    memcpy(&want, expected, 8);
    OSUninterruptibleSpinLock_Acquire(&lock);
    uint64_t cur = *(volatile uint64_t *)p;
    bool ok = cur == want;
    if (ok) *(volatile uint64_t *)p = desired;
    OSUninterruptibleSpinLock_Release(&lock);
    if (!ok) memcpy(expected, &cur, 8);
    return ok;
}

#define WK_FETCH_OP(name, op)                                         \
    uint64_t __atomic_fetch_##name##_8(volatile void *p, uint64_t v, int order) { \
        (void)order;                                                  \
        OSUninterruptibleSpinLock_Acquire(&lock);                     \
        uint64_t old = *(volatile uint64_t *)p;                       \
        *(volatile uint64_t *)p = old op v;                           \
        OSUninterruptibleSpinLock_Release(&lock);                     \
        return old;                                                   \
    }
WK_FETCH_OP(add, +)
WK_FETCH_OP(sub, -)
WK_FETCH_OP(and, &)
WK_FETCH_OP(or, |)
WK_FETCH_OP(xor, ^)
#endif
