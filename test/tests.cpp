// FileCopy integration tests for Linux.
// Compile: clang++ -std=c++23 -Wall -Wextra -pedantic test/tests.cpp -o /tmp/filecopy-tests
// Run:     /tmp/filecopy-tests build/debug/bin/FileCopy
// Run as a normal user. Only disposable test data is created.
// The same source is compiled as a temporary LD_PRELOAD library for fault tests.

#ifdef FILECOPY_INJECTOR

#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>

namespace
{
    int reads = 0;
    int writes = 0;

    bool enabled(const char* name)
    {
        const char* mode = std::getenv("FILECOPY_TEST_MODE");
        return mode && std::strstr(mode, name);
    }

    int access_mode(int fd)
    {
        const int flags = fcntl(fd, F_GETFL);
        return flags == -1 ? -1 : flags & O_ACCMODE;
    }

    void note(const char* message)
    {
        syscall(SYS_write, STDERR_FILENO, message, std::strlen(message));
    }
}

extern "C" ssize_t read(int fd, void* buffer, size_t count)
{
    auto real = reinterpret_cast<ssize_t (*)(int, void*, size_t)>(dlsym(RTLD_NEXT, "read"));
    if (fd >= 3 && access_mode(fd) == O_RDONLY)
    {
        ++reads;
        if (enabled("read_eintr") && reads == 1)
        {
            note("[test injected read EINTR]\n");
            errno = EINTR;
            return -1;
        }
        if (enabled("read_eio") && reads == 2)
        {
            note("[test injected read EIO]\n");
            errno = EIO;
            return -1;
        }
        if (enabled("short_read") && count > 997)
        {
            if (reads == 1) note("[test short read]\n");
            count = 997;
        }
    }
    return real(fd, buffer, count);
}

extern "C" ssize_t write(int fd, const void* buffer, size_t count)
{
    auto real = reinterpret_cast<ssize_t (*)(int, const void*, size_t)>(dlsym(RTLD_NEXT, "write"));
    if (fd >= 3 && access_mode(fd) == O_WRONLY)
    {
        ++writes;
        if (enabled("write_eintr") && writes == 1)
        {
            note("[test injected write EINTR]\n");
            errno = EINTR;
            return -1;
        }
        if (enabled("write_eio") && writes == 2)
        {
            note("[test injected write EIO]\n");
            errno = EIO;
            return -1;
        }
        if (enabled("write_zero") && writes == 1)
        {
            note("[test injected write zero]\n");
            return 0;
        }
        if (enabled("short_write") && count > 733)
        {
            if (writes == 1) note("[test short write]\n");
            count = 733;
        }
    }
    return real(fd, buffer, count);
}

extern "C" int fstat(int fd, struct stat* info) noexcept
{
    auto real = reinterpret_cast<int (*)(int, struct stat*)>(dlsym(RTLD_NEXT, "fstat"));
    const int kind = access_mode(fd);
    if (fd >= 3 &&
        ((kind == O_RDONLY && enabled("fstat_src_eio")) ||
         (kind == O_WRONLY && enabled("fstat_dst_eio"))))
    {
        note(kind == O_RDONLY ? "[test injected src fstat EIO]\n"
                             : "[test injected dst fstat EIO]\n");
        errno = EIO;
        return -1;
    }
    return real(fd, info);
}

extern "C" int ftruncate(int fd, off_t length) noexcept
{
    auto real = reinterpret_cast<int (*)(int, off_t)>(dlsym(RTLD_NEXT, "ftruncate"));
    if (fd >= 3 && access_mode(fd) == O_WRONLY && enabled("ftruncate_eio"))
    {
        note("[test injected ftruncate EIO]\n");
        errno = EIO;
        return -1;
    }
    return real(fd, length);
}

extern "C" int close(int fd)
{
    auto real = reinterpret_cast<int (*)(int)>(dlsym(RTLD_NEXT, "close"));
    const int kind = access_mode(fd);
    const int result = real(fd);

    // Linux releases the descriptor even when a late I/O error is reported.
    if (fd >= 3 && result == 0 &&
        ((kind == O_WRONLY && enabled("close_dst")) ||
         (kind == O_RDONLY && enabled("close_src"))))
    {
        note(kind == O_WRONLY ? "[test injected dst close EIO]\n"
                             : "[test injected src close EIO]\n");
        errno = EIO;
        return -1;
    }
    return result;
}

#else

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

// Public exit codes: update these expectations if the CLI contract changes.
namespace code
{
    constexpr int success = 0;
    constexpr int argument = 2;
    constexpr int open = 3;
    constexpr int read = 4;
    constexpr int write = 6;
    constexpr int close = 7;
    constexpr int cancelled = 8;
    constexpr int access = 10;
    constexpr int unknown = 11;
    constexpr int same_file = 12;
    constexpr int prepare_write = 13;
}

struct TempDirectory
{
    fs::path path;

    TempDirectory()
    {
        std::string pattern = (fs::temp_directory_path() / "filecopy-tests-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("mkdtemp failed");
        path = pattern;
    }

    TempDirectory(const TempDirectory&) = delete;
    TempDirectory& operator=(const TempDirectory&) = delete;

    ~TempDirectory()
    {
        // Restore access only to the explicitly created permission fixtures.
        std::error_code ec;
        for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec))
        {
            if (it->symlink_status(ec).type() != fs::file_type::directory) continue;
            for (const char* name : {"noaccess", "unreadable", "dst.bin"})
            {
                const auto fixture = it->path() / name;
                std::error_code ignored;
                const auto type = fs::symlink_status(fixture, ignored).type();
                if (type == fs::file_type::directory || type == fs::file_type::regular)
                    fs::permissions(fixture, fs::perms::owner_all, fs::perm_options::add, ignored);
            }
        }
        fs::remove_all(path, ec);
    }
};

void put(const fs::path& path, const std::string& data)
{
    std::ofstream out(path, std::ios::binary);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!out) throw std::runtime_error("Cannot write fixture: " + path.string());
}

std::string get(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot read fixture: " + path.string());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string make_data(size_t size)
{
    // Reproducible, non-periodic binary data, including zero bytes.
    std::mt19937 generator(0xF11EC0);
    std::string data(size, '\0');
    for (auto& byte : data) byte = static_cast<char>(generator() & 0xFF);
    return data;
}

bool equal_file(const fs::path& path, const std::string& desired)
{
    return fs::is_regular_file(path) && fs::file_size(path) == desired.size() &&
           get(path) == desired;
}

void permission(const fs::path& path, mode_t mode)
{
    if (chmod(path.c_str(), mode) == -1)
        throw std::runtime_error("chmod failed: " + path.string());
}

struct Result
{
    int exit_code;
    std::string out;
    std::string err;
};

int wait_for(pid_t child, std::chrono::seconds timeout = 5s)
{
    int status = 0;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline)
    {
        const pid_t result = waitpid(child, &status, WNOHANG);
        if (result == child)
            return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        if (result == -1 && errno != EINTR) return 125;
        std::this_thread::sleep_for(2ms);
    }
    kill(child, SIGKILL);
    while (waitpid(child, &status, 0) == -1 && errno == EINTR) {}
    return 124;
}

void redirect(int fd, const char* path, int flags)
{
    const int file = open(path, flags, 0600);
    if (file == -1 || dup2(file, fd) == -1) _exit(125);
    if (file != fd) close(file);
}

pid_t start(const fs::path& executable, const fs::path& cwd,
            const std::vector<std::string>& arguments, const fs::path& injector,
            const std::string& mode, int input_pipe = -1, int pipe_write = -1)
{
    const pid_t child = fork();
    if (child == -1) throw std::runtime_error("fork failed");
    if (child != 0) return child;

    if (chdir(cwd.c_str()) == -1) _exit(125);

    if (input_pipe >= 0)
    {
        if (dup2(input_pipe, STDIN_FILENO) == -1) _exit(125);
        close(input_pipe);
        close(pipe_write);
    }
    else redirect(STDIN_FILENO, "stdin.txt", O_RDONLY);

    redirect(STDOUT_FILENO, "stdout.txt", O_WRONLY | O_CREAT | O_TRUNC);
    redirect(STDERR_FILENO, "stderr.txt", O_WRONLY | O_CREAT | O_TRUNC);

    unsetenv("LD_PRELOAD");
    unsetenv("FILECOPY_TEST_MODE");
    if (!mode.empty())
    {
        if (setenv("LD_PRELOAD", injector.c_str(), 1) == -1 ||
            setenv("FILECOPY_TEST_MODE", mode.c_str(), 1) == -1) _exit(125);
    }

    std::vector<char*> argv;
    const std::string program = executable.string();
    argv.push_back(const_cast<char*>(program.c_str()));
    for (const auto& arg : arguments) argv.push_back(const_cast<char*>(arg.c_str()));
    argv.push_back(nullptr);
    execv(executable.c_str(), argv.data());
    _exit(127);
}

Result execute(const fs::path& exe, const fs::path& cwd,
               const std::vector<std::string>& arguments,
               const std::string& input, const fs::path& injector = {},
               const std::string& mode = "")
{
    put(cwd / "stdin.txt", input);
    const auto child = start(exe, cwd, arguments, injector, mode);
    const int status = wait_for(child);
    return {status, get(cwd / "stdout.txt"), get(cwd / "stderr.txt")};
}

fs::path find_source(const fs::path& binary)
{
    // Locate this project even when the runner is started in another directory.
    for (auto directory = binary.parent_path(); !directory.empty(); directory = directory.parent_path())
    {
        const auto candidate = directory / "test" / "tests.cpp";
        if (fs::is_regular_file(candidate)) return fs::canonical(candidate);
        if (directory == directory.root_path()) break;
    }
    if (fs::is_regular_file(__FILE__)) return fs::canonical(__FILE__);
    if (fs::is_regular_file("test/tests.cpp")) return fs::canonical("test/tests.cpp");
    throw std::runtime_error("Cannot locate test/tests.cpp to build the fault injector");
}

void build_injector(const fs::path& source, const fs::path& output)
{
    const pid_t child = fork();
    if (child == -1) throw std::runtime_error("fork failed");
    if (child == 0)
    {
        execlp("clang++", "clang++", "-std=c++23", "-shared", "-fPIC",
               "-DFILECOPY_INJECTOR", source.c_str(), "-o", output.c_str(),
               "-ldl", static_cast<char*>(nullptr));
        _exit(127);
    }
    if (wait_for(child, 30s) != 0)
        throw std::runtime_error("Failed to build temporary injector (clang++ required)");
}

class Tests
{
    using Setup = std::function<void(const fs::path&, const std::string&)>;
    using Check = std::function<bool(const fs::path&, const std::string&)>;

    fs::path exe;
    fs::path root;
    fs::path injector;
    std::string selected_case;
    int passed = 0;
    int total = 0;

    static const std::string& old_data()
    {
        static const std::string data(450000, 'X');
        return data;
    }

    static bool says_success(const std::string& output)
    {
        // Current FileCopy prints "Coping successfully!".
        return output.find("successfully") != std::string::npos;
    }

    void report(const std::string& name, const Result& result, int expected, bool checks)
    {
        ++total;
        const bool ok = result.exit_code == expected && checks;
        passed += ok;
        std::cout << (ok ? "[PASS] " : "[FAIL] ") << name
                  << " (exit " << result.exit_code << ", expected " << expected << ")\n";
        if (!ok)
        {
            std::cout << "  Additional checks: " << (checks ? "passed" : "failed") << '\n'
                      << "  stdout: " << result.out << '\n'
                      << "  stderr: " << result.err << '\n';
        }
    }

    void run(const std::string& name, std::vector<std::string> args, int expected,
             Setup setup = {}, std::string input = {}, Check check = {},
             std::string mode = {}, size_t size = 131073)
    {
        if (!selected_case.empty() && selected_case != name) return;
        if (!mode.empty() && !fs::exists(injector))
            build_injector(find_source(exe), injector);

        const auto dir = root / name;
        fs::create_directory(dir);
        const auto data = make_data(size);
        put(dir / "src.bin", data);
        if (setup) setup(dir, data);

        const auto result = execute(exe, dir, args, input, injector, mode);
        const bool content_ok = !check || check(dir, data);
        bool checks = content_ok &&
            (expected == code::success ? says_success(result.out) : !says_success(result.out));

        if (!mode.empty())
        {
            // Ensure the requested fault really happened, not just a matching exit code.
            for (const auto& entry : std::vector<std::pair<std::string, std::string>>{
                {"short_read", "[test short read]"},
                {"short_write", "[test short write]"},
                {"read_eintr", "[test injected read EINTR]"},
                {"write_eintr", "[test injected write EINTR]"},
                {"read_eio", "[test injected read EIO]"},
                {"write_eio", "[test injected write EIO]"},
                {"write_zero", "[test injected write zero]"},
                {"close_src", "[test injected src close EIO]"},
                {"close_dst", "[test injected dst close EIO]"},
                {"fstat_src_eio", "[test injected src fstat EIO]"},
                {"fstat_dst_eio", "[test injected dst fstat EIO]"},
                {"ftruncate_eio", "[test injected ftruncate EIO]"}})
            {
                if (mode.find(entry.first) != std::string::npos)
                    checks = checks && result.err.find(entry.second) != std::string::npos;
            }
        }
        if (mode == "fstat_src_eio" || mode == "fstat_dst_eio" || mode == "ftruncate_eio")
        {
            // The diagnostic must come from FileCopy, not the injector.
            std::string diagnostics = result.err;
            const auto marker = diagnostics.find("[test injected ");
            if (marker != std::string::npos)
            {
                const auto end = diagnostics.find('\n', marker);
                diagnostics.erase(marker, end == std::string::npos ? std::string::npos : end - marker + 1);
            }
            const bool diagnostic_ok = diagnostics.find_first_not_of(" \t\r\n") != std::string::npos;
            checks = checks && diagnostic_ok;
            std::cout << "  Files unchanged: " << (content_ok ? "yes" : "no") << '\n'
                      << "  Error diagnostic: " << (diagnostic_ok ? "present" : "missing") << '\n';
        }
        report(name, result, expected, checks);
    }

    void race()
    {
        const std::string name = "race_replace_destination_with_source_symlink";
        if (!selected_case.empty() && selected_case != name) return;
        const auto dir = root / name;
        fs::create_directory(dir);
        const auto data = make_data(131073);
        put(dir / "src.bin", data);
        put(dir / "dst.bin", old_data());

        int input[2];
        if (pipe(input) == -1) throw std::runtime_error("pipe failed");
        const auto child = start(exe, dir, {"src.bin", "dst.bin"}, {}, "", input[0], input[1]);
        close(input[0]);

        // Wait for the real overwrite prompt before changing ONLY the test fixture.
        bool prompted = false;
        const auto deadline = std::chrono::steady_clock::now() + 3s;
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (fs::exists(dir / "stdout.txt") &&
                get(dir / "stdout.txt").find("y/N:") != std::string::npos)
            {
                prompted = true;
                break;
            }
            std::this_thread::sleep_for(2ms);
        }
        if (prompted)
        {
            fs::remove(dir / "dst.bin");
            fs::create_symlink("src.bin", dir / "dst.bin");
            const auto sent = write(input[1], "y\n", 2);
            if (sent != 2) prompted = false;
        }
        close(input[1]);

        const int exit_code = wait_for(child);
        const Result result{exit_code, get(dir / "stdout.txt"), get(dir / "stderr.txt")};
        report(name, result, code::same_file,
               prompted && equal_file(dir / "src.bin", data) && !says_success(result.out));
    }

public:
    Tests(fs::path binary, fs::path temp, fs::path preload, std::string selection)
        : exe(std::move(binary)), root(std::move(temp)), injector(std::move(preload)),
          selected_case(std::move(selection)) {}

    int run_all()
    {
        const auto equal = [](const fs::path& d, const std::string& a)
        { return equal_file(d / "dst.bin", a); };
        const auto source_same = [](const fs::path& d, const std::string& a)
        { return equal_file(d / "src.bin", a); };
        const auto untouched = [](const fs::path& d, const std::string&)
        { return equal_file(d / "dst.bin", old_data()); };
        const auto old = [](const fs::path& d, const std::string&)
        { put(d / "dst.bin", old_data()); };
        const std::vector<std::string> copy{"src.bin", "dst.bin"};

        run("no_args", {}, code::argument);
        run("one_arg", {"src.bin"}, code::argument);
        run("extra_arg", {"src.bin", "dst.bin", "extra"}, code::argument);
        run("missing_source", {"missing.bin", "dst.bin"}, code::open, {}, "",
            [](const fs::path& d, const std::string&) { return !fs::exists(d / "dst.bin"); });
        run("missing_source_existing_dest", {"missing.bin", "dst.bin"}, code::open, old, "", untouched);

        for (const size_t size : {0, 1, 65535, 65536, 65537, 131072, 1048579, 8388611})
            run("copy_" + std::to_string(size), copy, code::success, {}, "", equal, "", size);

        run("overwrite_yes", copy, code::success, old, "y\n", equal);
        run("overwrite_uppercase_yes", copy, code::success, old, "Y\n", equal);
        for (const auto& entry : std::vector<std::pair<std::string, std::string>>{
            {"overwrite_no", "n\n"}, {"overwrite_uppercase_no", "N\n"},
            {"overwrite_empty", "\n"}, {"overwrite_invalid", "garbage\n"},
            {"overwrite_stdin_eof", ""}})
            run(entry.first, copy, code::cancelled, old, entry.second, untouched);

        run("same_path", {"src.bin", "src.bin"}, code::same_file, {}, "y\n", source_same);
        run("same_relative_path", {"src.bin", "./src.bin"}, code::same_file, {}, "y\n", source_same);
        run("same_hardlink", {"src.bin", "hard.bin"}, code::same_file,
            [](const fs::path& d, const std::string&) { fs::create_hard_link(d / "src.bin", d / "hard.bin"); },
            "y\n", source_same);
        run("same_symlink", {"src.bin", "same_link"}, code::same_file,
            [](const fs::path& d, const std::string&) { fs::create_symlink("src.bin", d / "same_link"); },
            "y\n", source_same);
        run("missing_parent", {"src.bin", "not_here/dst.bin"}, code::open);
        run("parent_not_directory", {"src.bin", "notdir/file"}, code::unknown,
            [](const fs::path& d, const std::string&) { put(d / "notdir", "x"); });
        run("symlink_loop", {"src.bin", "loop.bin"}, code::unknown,
            [](const fs::path& d, const std::string&) { fs::create_symlink("loop.bin", d / "loop.bin"); });
        run("permission_stat_denied", {"src.bin", "noaccess/file"}, code::access,
            [](const fs::path& d, const std::string&) {
                fs::create_directory(d / "noaccess"); permission(d / "noaccess", 0);
            });
        run("unreadable_source", {"unreadable", "dst.bin"}, code::open,
            [](const fs::path& d, const std::string& a) {
                put(d / "unreadable", a); permission(d / "unreadable", 0);
            });
        run("readonly_destination", copy, code::open,
            [&](const fs::path& d, const std::string& a) {
                old(d, a); permission(d / "dst.bin", 0400);
            }, "y\n", untouched);
        run("writeonly_destination_no", copy, code::cancelled,
            [&](const fs::path& d, const std::string& a) {
                old(d, a); permission(d / "dst.bin", 0200);
            }, "n\n", [&](const fs::path& d, const std::string& a) {
                permission(d / "dst.bin", 0600); return untouched(d, a);
            });
        run("directory_as_source", {"source_dir", "dst.bin"}, code::read,
            [](const fs::path& d, const std::string&) { fs::create_directory(d / "source_dir"); });
        run("directory_as_destination", {"src.bin", "destination_dir"}, code::open,
            [](const fs::path& d, const std::string&) { fs::create_directory(d / "destination_dir"); }, "y\n");
        run("device_full", {"src.bin", "/dev/full"}, code::write, {}, "y\n");
        run("device_null", {"src.bin", "/dev/null"}, code::success, {}, "y\n");
        run("dangling_destination_symlink", {"src.bin", "missing_link"}, code::success,
            [](const fs::path& d, const std::string&) { fs::create_symlink("target.bin", d / "missing_link"); }, "",
            [](const fs::path& d, const std::string& a) { return equal_file(d / "target.bin", a); });

        run("inject_short_read", copy, code::success, {}, "", equal, "short_read");
        run("inject_short_write", copy, code::success, {}, "", equal, "short_write");
        run("inject_read_eintr", copy, code::success, {}, "", equal, "read_eintr");
        run("inject_write_eintr", copy, code::success, {}, "", equal, "write_eintr");
        run("inject_read_eio", copy, code::read, {}, "", {}, "read_eio");
        run("inject_write_eio", copy, code::write, {}, "", {}, "write_eio");
        run("inject_write_zero", copy, code::write, {}, "", {}, "write_zero");
        run("inject_close_eio", copy, code::close, {}, "", equal, "close_dst");
        race();

        if (selected_case.empty())
            std::cout << "\nOriginal suite: " << passed << "/" << total << '\n';
        const int original_passed = passed;
        const int original_total = total;

        run("extra_close_source_eio", copy, code::close, {}, "", equal, "close_src");
        run("extra_both_close_eio", copy, code::close, {}, "", equal, "close_src,close_dst");
        run("extra_read_and_close_eio", copy, code::read, {}, "", {}, "read_eio,close_dst");
        run("extra_write_and_close_eio", copy, code::write, {}, "", {}, "write_eio,close_dst");
        const int close_passed = passed;
        const int close_total = total;

        // A metadata/truncate error must not modify either existing file.
        const auto both_untouched = [&](const fs::path& d, const std::string& a)
        { return source_same(d, a) && untouched(d, a); };

        run("inject_fstat_source_eio", copy, code::prepare_write, old, "y\n",
            both_untouched, "fstat_src_eio");
        run("inject_fstat_destination_eio", copy, code::prepare_write, old, "y\n",
            both_untouched, "fstat_dst_eio");
        run("inject_ftruncate_eio", copy, code::prepare_write, old, "y\n",
            both_untouched, "ftruncate_eio");

        if (total == 0)
        {
            std::cerr << "Unknown test case: " << selected_case << '\n';
            return 2;
        }
        if (selected_case.empty())
        {
            std::cout << "Extra close tests: " << close_passed - original_passed << "/"
                      << close_total - original_total << '\n';
            std::cout << "Metadata and truncate tests: " << passed - close_passed << "/"
                      << total - close_total << '\n';
            std::cout << "Total: " << passed << "/" << total << '\n';
        }
        return passed == total ? 0 : 1;
    }
};

int main(int argc, char* argv[])
{
    if (argc != 2 && argc != 3)
    {
        std::cerr << "Usage: " << argv[0] << " path/to/FileCopy [test-case]\n";
        return 2;
    }
    if (geteuid() == 0)
    {
        std::cerr << "Run the suite as a normal user (permission tests require it).\n";
        return 2;
    }

    try
    {
        std::signal(SIGPIPE, SIG_IGN);
        const auto binary = fs::canonical(argv[1]);
        if (!fs::is_regular_file(binary) || access(binary.c_str(), X_OK) != 0)
            throw std::runtime_error("FileCopy is not executable");

        TempDirectory temporary;
        const auto injector = temporary.path / "inject.so";
        std::cout << "Testing " << binary << "\n\n";
        Tests tests(binary, temporary.path, injector, argc == 3 ? argv[2] : "");
        return tests.run_all();
    }
    catch (const std::exception& error)
    {
        std::cerr << "Test harness error: " << error.what() << '\n';
        return 2;
    }
}

#endif

