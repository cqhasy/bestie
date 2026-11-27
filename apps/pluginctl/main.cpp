#include <bestie/plugin/registry.hpp>

#include <charconv>
#include <fstream>
#include <iostream>
#include <utility>

namespace bp = bestie::plugin;

namespace {
void usage() {
    std::cerr << "usage: bestie-pluginctl <metadata.db> list\n"
              << "       bestie-pluginctl <metadata.db> install <file.bestie-plugin>\n"
              << "       bestie-pluginctl <metadata.db> register-descriptor <fixture.json>\n"
              << "       bestie-pluginctl <metadata.db> configure <expected-revision> [<slot> <id> <version> <contribution>]...\n"
              << "       bestie-pluginctl <metadata.db> uninstall <id> <version>\n"
              << "       bestie-pluginctl <metadata.db> compact\n";
}

std::string read_bounded(const std::filesystem::path& path, std::size_t limit) {
    if (!std::filesystem::is_regular_file(path)) throw std::runtime_error("expected a regular input file");
    std::ifstream stream(path, std::ios::binary);
    if (!stream) throw std::runtime_error("cannot open input file");
    std::string result(limit + 1, '\0');
    stream.read(result.data(), static_cast<std::streamsize>(result.size()));
    if (stream.bad() || (stream.fail() && !stream.eof())) throw std::runtime_error("cannot read input file");
    result.resize(static_cast<std::size_t>(stream.gcount()));
    if (result.size() > limit) throw bp::Error(bp::ErrorCode::limit, "input file exceeds size limit");
    return result;
}

bp::Revision revision(std::string_view input) {
    bp::Revision rev{};
    const auto [end, error] = std::from_chars(input.data(), input.data() + input.size(), rev);
    if (error != std::errc{} || end != input.data() + input.size() || rev < 0)
        throw std::runtime_error("invalid assembly revision");
    return rev;
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 3) { usage(); return 2; }
    const std::string_view command = argv[2];
    try {
        if (command == "list" && argc == 3) {
            bp::Registry registry(argv[1]);
            const auto config = registry.assembly();
            std::cout << "revision " << config.revision << '\n';
            for (const auto& entry : registry.installed()) {
                std::cout << "installed " << entry.package.id << ' ' << entry.package.version;
                if (entry.archive_bytes) std::cout << " archive-bytes=" << *entry.archive_bytes;
                else std::cout << " descriptor-only";
                std::cout << '\n';
            }
            for (const auto& binding : config.bindings)
                std::cout << "bound " << binding.slot << ' ' << binding.package.id << ' '
                          << binding.package.version << ' ' << binding.contribution << '\n';
        } else if (command == "install" && argc == 4) {
            const std::filesystem::path path(argv[3]);
            if (path.extension() != ".bestie-plugin") throw std::runtime_error("expected a .bestie-plugin file");
            const auto bytes = read_bounded(path, bp::max_archive_bytes);
            bp::Registry registry(argv[1]);
            const auto package = registry.install_archive(std::as_bytes(std::span(bytes.data(), bytes.size())));
            std::cout << "installed (not activated; local/unverified publisher) "
                      << package.id << ' ' << package.version << '\n';
        } else if (command == "register-descriptor" && argc == 4) {
            const auto bytes = read_bounded(argv[3], bp::max_manifest_bytes);
            bp::Registry registry(argv[1]);
            const auto package = registry.install(bytes);
            std::cout << "registered (not activated) " << package.id << ' ' << package.version << '\n';
        } else if (command == "configure" && argc >= 4 && (argc - 4) % 4 == 0) {
            const auto expected = revision(argv[3]);
            std::vector<bp::Binding> bindings;
            for (int i = 4; i < argc; i += 4) bindings.push_back({argv[i], {argv[i + 1], argv[i + 2]}, argv[i + 3]});
            bp::Registry registry(argv[1]);
            const auto committed = registry.configure(expected, std::move(bindings));
            std::cout << "revision " << committed << '\n';
        } else if (command == "uninstall" && argc == 5) {
            bp::Registry registry(argv[1]);
            std::cout << (registry.uninstall({argv[3], argv[4]}) ? "removed" : "not installed") << '\n';
        } else if (command == "compact" && argc == 3) {
            bp::Registry registry(argv[1]);
            registry.compact();
            std::cout << "compacted\n";
        } else {
            usage();
            return 2;
        }
    } catch (const bp::Error& error) {
        std::cerr << "bestie-pluginctl: " << error.what() << '\n';
        return error.code() == bp::ErrorCode::busy ? 3 : 1;
    } catch (const std::exception& error) {
        std::cerr << "bestie-pluginctl: " << error.what() << '\n';
        return 1;
    }
}
