#include "lufsmaxx/Version.h"
#include <cstdio>
#include <cstring>

int main()
{
    if (std::strlen(lufsmaxx::dspVersion()) == 0) { std::puts("FAIL: empty version"); return 1; }
    std::printf("lufsmaxx dsp %s: ok\n", lufsmaxx::dspVersion());
    return 0;
}
