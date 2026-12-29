/* Pass the uncompressed local KingOfTheAir.params as argv[1]. */
#include <assert.h>
#include "../../android/host/ss_onslaught.inc"

int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *f = fopen(argv[1], "rb");
    assert(f);
    static char data[524289];
    size_t n = fread(data, 1, sizeof data, f);
    assert(n && n < sizeof data && feof(f));
    fclose(f);
    onslaught state;
    assert(onslaught_init(&state, data));
    assert(state.end_wave == 20);
    unsigned order[8] = {0};
    assert(!onslaught_wave(&state, 1, order));
    assert(!onslaught_init(&state, ""));
    for (unsigned w = 1; w <= state.end_wave; ++w) {
        for (unsigned i = 0; i < 8; ++i) order[i] = (i + w - 1) % 8;
        assert(!onslaught_wave(&state, w + 1, order));
        assert(onslaught_wave(&state, w, order) == 1 + (w == state.end_wave));
        assert(!onslaught_wave(&state, w, order));
        if (!(w % 8))
            for (unsigned i = 1; i < 8; ++i) assert(state.points[0] == state.points[i]);
        printf("wave %u leader %u points", w, order[0]);
        for (unsigned i = 0; i < 8; ++i) printf(" %u", state.points[i]);
        puts("");
    }
    assert(!onslaught_wave(&state, 21, order));
    assert(onslaught_init(&state, data));
    assert(!state.waves && !state.points[0]);
    return 0;
}
