/* Standalone smoke driver when libFuzzer/clang is unavailable.
 * Mutates seed corpus and calls LLVMFuzzerTestOneInput for a fixed budget. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void mutate(uint8_t *buf, size_t n, unsigned *rng) {
    size_t i;
    if (n == 0) return;
    *rng = *rng * 1103515245u + 12345u;
    i = *rng % n;
    buf[i] ^= (uint8_t)(*rng >> 16);
    if (n > 4 && (*rng & 7u) == 0) {
        size_t cut = (*rng % n) + 1;
        if (cut < n) memset(buf + cut, 0, 1);
    }
}

int main(int argc, char **argv) {
    unsigned rounds = 200;
    unsigned rng = (unsigned)time(NULL) ^ 0xC0FFEEu;
    uint8_t seed[4096];
    size_t seedn = 0;
    unsigned r;
    const char *env = getenv("FUZZ_SMOKE_ROUNDS");
    if (env && env[0]) rounds = (unsigned)atoi(env);
    if (rounds < 1) rounds = 1;
    if (rounds > 100000) rounds = 100000;

    if (argc > 1) {
        FILE *f = fopen(argv[1], "rb");
        if (f) {
            seedn = fread(seed, 1, sizeof(seed), f);
            fclose(f);
        }
    }
    if (seedn == 0) {
        static const char def[] = "0707010000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000b00000000TRAILER!!!\0";
        seedn = sizeof(def) - 1;
        if (seedn > sizeof(seed)) seedn = sizeof(seed);
        memcpy(seed, def, seedn);
    }

    for (r = 0; r < rounds; r++) {
        uint8_t buf[4096];
        size_t n = seedn;
        if (n > sizeof(buf)) n = sizeof(buf);
        memcpy(buf, seed, n);
        if (r) mutate(buf, n, &rng);
        /* Truncation mutations */
        if (r & 1) n = n ? (n / 2 + 1) : 0;
        LLVMFuzzerTestOneInput(buf, n);
    }
    return 0;
}
