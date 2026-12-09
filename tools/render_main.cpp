// lufsmaxx-render: offline renderer. Everything lives in Render.cpp so the tests can call it.

#include <exception>
#include <iostream>
#include <string>
#include <vector>

#include "Render.h"

int main (int argc, char** argv)
{
    try
    {
        std::vector<std::string> args;
        for (int i = 1; i < argc; ++i)
            args.emplace_back (argv[i]);
        return lufsmaxx::tools::runRenderCli (args, std::cout, std::cerr);
    }
    catch (const std::exception& e)
    {
        std::cerr << "lufsmaxx-render: " << e.what() << '\n';
        return 1;
    }
}
