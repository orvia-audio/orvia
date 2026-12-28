// Validate the x86 fallback independent of the build host's CPU dispatch.
#include "../mix/kernels.c"
#include <assert.h>
#include <math.h>

int main(void) {
#if defined(__x86_64__) || defined(_M_X64)
    for (unsigned raw = 0; raw <= UINT16_MAX; ++raw) {
        if ((raw & 0x7c00) == 0x7c00) continue;
        uint16_t bits = (uint16_t)raw;
        int exp = (raw >> 10) & 31;
        int significand = (raw & 1023) + (exp ? 1024 : 0);
        float expected = ldexpf((float)significand, exp ? exp - 25 : -24);
        if (raw & 0x8000) expected = -expected;
        float result = expand_half(bits);
        assert(memcmp(&expected, &result, sizeof(result)) == 0);
    }
#endif
    return 0;
}
