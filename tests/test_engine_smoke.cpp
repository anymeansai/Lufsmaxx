// Engine-level properties that must hold for any implementation of lufsmaxx::Limiter.

#include "TestUtil.h"
#include "lufsmaxx/Limiter.h"
#include "lufsmaxx/Version.h"

#include <cstring>

using namespace lufsmaxx;

int main()
{
    CHECK (std::strlen (dspVersion()) > 0);

    for (double fs : { 44100.0, 48000.0, 96000.0 })
    {
        Limiter lim;
        const int maxBlock = 512;
        lim.prepare (fs, 2, maxBlock);
        CHECK (lim.latencySamples() >= 0);

        Settings s;
        s.gainDb = 12.0f;
        s.outputDb = -1.0f;
        const float ceiling = std::pow (10.0f, -1.0f / 20.0f);

        auto l = testutil::noise (48000, 11, 0.9f);
        auto r = testutil::noise (48000, 12, 0.9f);
        double peak = 0.0;
        long allocs = 0;
        testutil::forRandomBlocks (static_cast<int> (l.size()), maxBlock, 5, [&] (int pos, int n)
        {
            float* io[2] = { l.data() + pos, r.data() + pos };
            testutil::AllocGuard g;
            lim.process (io, n, s);
            allocs += g.count();
        });
        peak = std::max (testutil::maxAbs (l), testutil::maxAbs (r));
        CHECK_MSG (peak <= ceiling * 1.000001, "peak %.6f above ceiling %.6f at %.0f Hz", peak, static_cast<double> (ceiling), fs);
        CHECK_MSG (allocs == 0, "%ld allocations in process()", allocs);
    }

    return testutil::finish ("test_engine_smoke");
}
