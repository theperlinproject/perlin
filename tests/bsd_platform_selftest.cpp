#include "util/ExecutablePath.hpp"
#include "util/Paths.hpp"
#include "util/Platform.hpp"
#include "util/SystemInfo.hpp"
#include "util/GamePerformance.hpp"
#include <filesystem>
#include <expected>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <cstdlib>
#include <sys/stat.h>
namespace fs = std::filesystem;
using perlin::paths::detail::ResolveExecutable;
static unsigned checks;
static void require(bool ok, const char* message) {
    ++checks;
    if (!ok)
        throw std::runtime_error(message);
}
int main(int argc, char** argv) {
    if (argc < 1)
        return 1;
    try {
        const std::expected<int, int> cxx23{42};
        require(cxx23 && *cxx23 == 42, "C++23 expected support");
        perlin::paths::RememberExecutablePath(argv[0]);
        const auto exe = perlin::paths::ExePath();
        require(!exe.empty() && fs::is_regular_file(exe), "executable path");
        require(fs::path(exe).is_absolute(), "absolute executable path");
#if defined(__OpenBSD__)
        static_assert(perlin::platform::kOs == perlin::platform::Os::OpenBsd);
#elif defined(__NetBSD__)
        static_assert(perlin::platform::kOs == perlin::platform::Os::NetBsd);
#endif
        char pattern[] = "/tmp/perlin-paths-XXXXXX";
        char* tmp = mkdtemp(pattern);
        require(tmp != nullptr, "temporary directory");
        struct Cleanup {
            fs::path cwd, path;
            ~Cleanup() {
                std::error_code ec;
                fs::current_path(cwd, ec);
                fs::remove_all(path, ec);
            }
        } cleanup{fs::current_path(), tmp};
        fs::current_path(tmp);
        fs::create_directory("bin space");
        fs::create_directory("not-a-file");
        std::ofstream("bin space/Perlin") << "fixture";
        require(chmod("bin space/Perlin", 0700) == 0, "executable permission");
        std::ofstream("not-executable") << "fixture";
        require(chmod("not-executable", 0600) == 0, "nonexecutable permission");
        fs::create_symlink("bin space/Perlin", "link");
        const auto expected = fs::canonical("bin space/Perlin").generic_string();
        require(ResolveExecutable("Perlin", "missing:bin space") == expected, "PATH search");
        require(ResolveExecutable("./bin space/Perlin", nullptr) == expected, "relative path");
        require(ResolveExecutable(expected, nullptr) == expected, "absolute path");
        require(ResolveExecutable("link", "") == expected, "empty PATH component");
        require(ResolveExecutable("link", "missing:") == expected, "trailing empty component");
        require(ResolveExecutable("link", nullptr).empty(), "unset PATH");
        require(ResolveExecutable("not-a-file", ".").empty(), "reject directory");
        require(ResolveExecutable("not-executable", ".").empty(), "reject non-executable");
        require(ResolveExecutable("missing/Perlin", "bin space").empty(), "no fallback for explicit path");
        require(ResolveExecutable("", ".").empty(), "empty argv0");
        require(ResolveExecutable(std::string_view("link\0bad", 8), ".").empty(), "embedded NUL");
        require(perlin::paths::ExePath() == exe, "cwd independent executable path");
        require(perlin::paths::ExeDir() == fs::path(exe).parent_path().generic_string(),
                "executable directory");
        require(perlin::sysinfo::CpuThreads() > 0, "CPU count");
        require(perlin::sysinfo::TotalMemory() > 0, "physical memory");
        require(perlin::sysinfo::ProcessMemory() > 0, "RSS");
        require(perlin::sysinfo::ProcessPeakMemory() > 0, "peak RSS");
        require(perlin::performance::CurrentThreadCpuMilliseconds() >= 0.0, "thread CPU time");
        std::cout << perlin::platform::kName << " platform: " << checks << " checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
