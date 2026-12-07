#include "orgchart/cli.hpp"
#include "orgchart/render.hpp"

#include <exception>
#include <iostream>
#include <string_view>
#include <vector>

int main(int argc, char* argv[]) {
    try {
        std::vector<std::string_view> args;
        if (argc > 1 && argv != nullptr) {
            args.reserve(static_cast<std::size_t>(argc - 1));
            for (int i = 1; i < argc; ++i) {
                args.emplace_back(argv[i] != nullptr ? argv[i] : "");
            }
        }

        const auto env = orgchart::TerminalEnv::detect_from_system();
        return orgchart::run_cli(args, std::cin, std::cout, std::cerr, env);
    } catch (const std::exception& ex) {
        std::cerr << "fatal: " << ex.what() << '\n';
        return 1;
    } catch (...) {
        std::cerr << "fatal: unknown error\n";
        return 1;
    }
}
