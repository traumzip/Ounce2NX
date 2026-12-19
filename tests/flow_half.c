/* Which dispatches of a slowly changing effect are left out (o2n/flowhalf.h,
 * tests/test_flow_half.py). The keys are made up: the profile gives a game's. */

#include "o2n/flowhalf.h"

#include <stdio.h>

static int g_bad;
#define CHECK(c)                                              \
    do {                                                      \
        if (!(c)) {                                           \
            printf("line %d: %s\n", __LINE__, #c);            \
            g_bad++;                                          \
        }                                                     \
    } while (0)

#define STEPS 5u
static const uint64_t k[STEPS] = {0x1111111111111111ull, 0x2222222222222222ull,
                                  0x3333333333333333ull, 0x4444444444444444ull,
                                  0x5555555555555555ull};
/* What makes the visible map, and another effect's shader. */
static const uint64_t k_always[] = {0xaaaaaaaaaaaaaaaaull, 0xbbbbbbbbbbbbbbbbull,
                                    0xccccccccccccccccull};

static O2nFlowHalf make(uint32_t every)
{
    O2nFlowHalf f = {.n = STEPS, .every = every};
    for (uint32_t i = 0; i < STEPS; i++) {
        f.keys[i] = k[i];
    }
    return f;
}

/* One frame's round; how many of the five were left out. */
static uint32_t frame(O2nFlowHalf *f, uint64_t present)
{
    uint32_t left = 0;
    for (uint32_t i = 0; i < STEPS; i++) {
        left += o2n_flow_skip(f, k[i], 1, present);
    }
    for (uint32_t i = 0; i < 3; i++) {
        CHECK(!o2n_flow_skip(f, k_always[i], 1, present));
    }
    return left;
}

int main(void)
{
    O2nFlowHalf f = make(0);
    /* The first one runs, then every other one, all five or none. */
    for (uint64_t p = 100; p < 140; p++) {
        CHECK(frame(&f, p) == ((p & 1) ? STEPS : 0u));
    }
    CHECK(f.rounds == 40 && f.left == 20);

    /* Two rounds before one present (the service is ahead of the screen). */
    CHECK(frame(&f, 140) == 0);
    CHECK(frame(&f, 140) == STEPS);
    CHECK(frame(&f, 140) == 0);

    /* After a pause (a scene's load) the first round runs, whatever the last
       one did. */
    CHECK(frame(&f, 140 + 2 + 1) == 0);
    CHECK(frame(&f, 144) == STEPS);
    CHECK(frame(&f, 900) == 0);
    CHECK(frame(&f, 901) == STEPS);

    /* A round left out never loses a step of another order or queue. */
    CHECK(frame(&f, 902) == 0);
    CHECK(o2n_flow_skip(&f, k[0], 1, 903));
    CHECK(!o2n_flow_skip(&f, k[2], 1, 903)); /* the second is missing */
    CHECK(!o2n_flow_skip(&f, k[1], 1, 903));
    CHECK(!o2n_flow_skip(&f, k[3], 1, 903));
    CHECK(frame(&f, 904) == 0);
    CHECK(o2n_flow_skip(&f, k[0], 1, 905));
    CHECK(!o2n_flow_skip(&f, k[1], 0, 905)); /* another queue */
    CHECK(!o2n_flow_skip(&f, k[4], 1, 905));

    /* One of four: three left out after each that runs. */
    O2nFlowHalf h = make(4);
    for (uint64_t p = 0; p < 40; p++) {
        CHECK(frame(&h, 200 + p) == (p % 4 ? STEPS : 0u));
    }
    CHECK(h.rounds == 40 && h.left == 30);
    /* Never one older than four presents. */
    CHECK(frame(&h, 240) == 0);
    CHECK(frame(&h, 244) == STEPS);
    CHECK(frame(&h, 245) == 0);
    CHECK(frame(&h, 900) == 0);

    /* Steps without a first one run. */
    O2nFlowHalf g = make(0);
    for (uint32_t i = 1; i < STEPS; i++) {
        CHECK(!o2n_flow_skip(&g, k[i], 1, 5));
    }
    /* The present count never goes back; if it did, the round runs. */
    CHECK(frame(&g, 50) == 0);
    CHECK(frame(&g, 3) == 0);

    /* A round of one shader. */
    O2nFlowHalf one = {.keys = {k[2]}, .n = 1};
    CHECK(!o2n_flow_skip(&one, k[2], 0, 10));
    CHECK(o2n_flow_skip(&one, k[2], 0, 11));
    CHECK(!o2n_flow_skip(&one, k[2], 0, 12));
    CHECK(!o2n_flow_skip(&one, k[0], 0, 13));

    /* No shaders listed: nothing is left out. */
    O2nFlowHalf none = {0};
    CHECK(!o2n_flow_skip(&none, k[0], 0, 1) && !o2n_flow_skip(&none, k[0], 0, 2));
    printf("%s\n", g_bad ? "FAILED" : "flow half passed");
    return g_bad != 0;
}
