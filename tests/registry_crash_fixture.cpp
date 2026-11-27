#include <bestie/plugin/registry.hpp>

#include <sqlite3.h>

#include <chrono>
#include <fstream>
#include <iostream>
#include <thread>

namespace bp = bestie::plugin;
namespace fs = std::filesystem;

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    try {
        bp::Registry host(argv[1]);
        const auto package = host.install(R"({"schemaVersion":1,"id":"test.crash","version":"1.0.0","contributions":[{"id":"sample","interface":"sample.v1"}]})");
        host.configure(0, {{"sample", package, "sample"}});
        auto utf8 = fs::path(argv[1]).u8string();
        sqlite3* conn{};
        const auto opened = sqlite3_open(reinterpret_cast<const char*>(utf8.c_str()), &conn);
        std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(conn, sqlite3_close);
        if (opened != SQLITE_OK) throw std::runtime_error("cannot open crash fault injector");
        // Deliberately bypass the application's API in this test-only helper.
        // A small page cache and a large insert force uncommitted pages out.
        const char* sql = "PRAGMA cache_size=2; BEGIN IMMEDIATE; DELETE FROM bindings;"
                          "UPDATE assembly SET revision=99;"
                          "INSERT INTO archives VALUES('test.crash','1.0.0',zeroblob(4194304));";
        if (sqlite3_exec(db.get(), sql, nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(db.get()));
        if (sqlite3_db_cacheflush(db.get()) != SQLITE_OK) throw std::runtime_error("cannot flush dirty pages");
        std::ofstream ready(argv[2], std::ios::binary);
        ready << "ready\n";
        ready.close();
        if (!ready) throw std::runtime_error("cannot signal readiness");
        std::this_thread::sleep_for(std::chrono::seconds(30));
        return 2; // The parent should forcibly terminate us, never run cleanup.
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
