#include <chrono>
#include <csignal>
#include <fstream>
#include <iostream>
#include <string_view>
#include <thread>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const std::string_view mode = argv[1];
    if (mode == "output" && argc == 3) {
        std::cout << argv[2];
        return 0;
    }
    if (mode == "crash") {
        std::cout << "discard this partial result" << std::flush;
        std::signal(SIGTERM, SIG_DFL);
        std::raise(SIGTERM);
        return 3;
    }
    if (mode == "large") {
        for (int i = 0; i < 100; ++i) std::cout << std::string(1024, 'x');
        return 0;
    }
    if (mode == "wait" && argc == 3) {
#ifdef _WIN32
        const auto pid = _getpid();
#else
        const auto pid = getpid();
#endif
        std::cout << "discard this partial result" << std::flush;
        std::ofstream ready(argv[2]);
        ready << pid << '\n';
        ready.close();
        if (!ready) return 4;
        std::this_thread::sleep_for(std::chrono::seconds(20));
        return 0;
    }
    return 2;
}
