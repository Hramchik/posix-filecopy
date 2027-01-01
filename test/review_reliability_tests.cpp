// Linux integration tests. Build the injector once as libreview_reliability_injector.so
// next to this executable. Run: ReviewReliabilityTests <FileCopy> <case-name>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace std::string_view_literals;

namespace
{
    struct Case
    {
        std::string_view name;
        const char* fault;
        int expected;
        std::string_view operation = {};
        std::string_view file = {};
    };

    constexpr Case cases[] = {
        {"eintr_open_source", "eintr_open_source", 0},
        {"eintr_open_destination", "eintr_open_destination", 0},
        {"eintr_fstat_source", "eintr_fstat_source", 0},
        {"eintr_fstat_destination", "eintr_fstat_destination", 0},
        {"eintr_ftruncate", "eintr_ftruncate", 0},
        {"diagnose_open_source", "open_source", 3, "open", "src.bin"},
        {"diagnose_open_destination", "open_destination", 3, "open", "dst.bin"},
        {"diagnose_fstat_source", "fstat_source", 13, "metadata", "src.bin"},
        {"diagnose_fstat_destination", "fstat_destination", 13, "metadata", "dst.bin"},
        {"diagnose_ftruncate", "ftruncate", 13, "truncat", "dst.bin"},
        {"diagnose_close_source", "close_source", 7, "clos", "src.bin"},
        {"diagnose_close_destination", "close_destination", 7, "clos", "dst.bin"},
        {"diagnose_same_file", "", 12},
        {"read_eio_state", "read", 4, "read", "src.bin"},
        {"write_eio_state", "write", 6, "writ", "dst.bin"},
        // Proposed policies, separate from regression checks.
        {"proposed_preserve_read", "read", 4, "read", "src.bin"},
        {"proposed_preserve_write", "write", 6, "writ", "dst.bin"},
        {"proposed_cleanup_prepare", "ftruncate", 13, "truncat", "dst.bin"},
        {"proposed_handle_sigpipe", "broken_fifo", 6, "writ", "dst.bin"},
        // Observations only. Blocking, explicit refusal and SIGPIPE are reported.
        {"observe_fifo_source", "", -1},
        {"observe_fifo_destination", "", -1},
        {"observe_sigpipe", "broken_fifo", -1},
    };

    void require(bool ok, const char* message)
    {
        if (!ok) throw std::runtime_error(message);
    }

    struct TempDirectory
    {
        char path[64] = "/tmp/filecopy-reliability-XXXXXX";

        TempDirectory() { require(mkdtemp(path), "mkdtemp failed"); }
        ~TempDirectory()
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    };

    void put(const fs::path& path, const std::string& data)
    {
        std::ofstream out(path, std::ios::binary);
        out << data;
        out.close();
        require(out.good(), "fixture write failed");
    }

    std::string get(const fs::path& path)
    {
        require(fs::is_regular_file(fs::symlink_status(path)), "expected regular file");
        std::ifstream in(path, std::ios::binary);
        require(in.good(), "fixture open failed");
        return {std::istreambuf_iterator<char>(in), {}};
    }

    struct Result
    {
        int code = -1;
        int signal = 0;
        bool timeout = false;
    };

    Result run(const fs::path& program, const fs::path& dir, const Case& test)
    {
        const auto library = fs::read_symlink("/proc/self/exe").parent_path()
                             / "libreview_reliability_injector.so";
        if (*test.fault) require(fs::is_regular_file(library), "missing injector");
        const auto pid = fork();
        require(pid >= 0, "fork failed");
        if (pid == 0)
        {
            sigset_t signals;
            sigemptyset(&signals);
            if (signal(SIGPIPE, SIG_DFL) == SIG_ERR ||
                sigprocmask(SIG_SETMASK, &signals, nullptr) || chdir(dir.c_str()) ||
                !freopen("answer", "r", stdin) || !freopen("out", "w", stdout) ||
                !freopen("err", "w", stderr) || setenv("LC_ALL", "C", 1)) _exit(125);

            if (test.fault == "broken_fifo"sv)
            {
                const int reader = open("dst.bin", O_RDONLY | O_NONBLOCK);
                if (reader < 0 || setenv("REVIEW_READER", std::to_string(reader).c_str(), 1))
                    _exit(125);
            }
            if (*test.fault && (setenv("LD_PRELOAD", library.c_str(), 1) ||
                                setenv("REVIEW_FAULT", test.fault, 1))) _exit(125);
            execl(program.c_str(), program.c_str(), "src.bin", "dst.bin", nullptr);
            _exit(126);
        }

        const auto deadline = std::chrono::steady_clock::now() + 2s;
        int status = 0;
        while (true)
        {
            const auto result = waitpid(pid, &status, WNOHANG);
            if (result == pid) break;
            require(result >= 0 || errno == EINTR, "waitpid failed");
            if (std::chrono::steady_clock::now() >= deadline)
            {
                kill(pid, SIGKILL);
                while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
                return {.timeout = true};
            }
            std::this_thread::sleep_for(5ms);
        }
        if (WIFSIGNALED(status)) return {.signal = WTERMSIG(status)};
        return {.code = WEXITSTATUS(status)};
    }

    void check(const fs::path& program, const Case& test)
    {
        TempDirectory temp;
        const fs::path dir = temp.path;
        const auto src = dir / "src.bin";
        const auto dst = dir / "dst.bin";
        const bool fifoSrc = test.name == "observe_fifo_source";
        const bool broken = test.fault == "broken_fifo"sv;
        const bool fifoDst = test.name == "observe_fifo_destination" || broken;
        const bool missing = test.name == "proposed_cleanup_prepare";
        std::string data;
        for (int i = 0; i < 1024; ++i) data += static_cast<char>(i % 251);
        const std::string old(2048, 'Z');
        put(dir / "answer", "y\n");
        if (fifoSrc) require(mkfifo(src.c_str(), 0600) == 0, "source FIFO failed");
        else put(src, data);
        if (fifoDst) require(mkfifo(dst.c_str(), 0600) == 0, "destination FIFO failed");
        else if (test.expected == 12) fs::create_hard_link(src, dst);
        else if (!missing) put(dst, old);

        const Result result = run(program, dir, test);
        if (result.timeout) std::cout << " timeout (2s)";
        else if (result.signal) std::cout << " signal=" << result.signal;
        else std::cout << " exit=" << result.code;
        auto error = get(dir / "err");
        std::replace(error.begin(), error.end(), '\n', ' ');
        if (!error.empty()) std::cout << " stderr=[" << error.substr(0, 180) << "]";
        require(result.code != 125 && result.code != 126, "child setup/exec failed");
        if (fifoSrc) require(fs::is_fifo(fs::symlink_status(src)), "source FIFO changed");
        else require(get(src) == data, "source changed");

        // A program that refuses FIFOs up front never reaches write().
        const bool refused = broken && result.code > 0 && !error.empty() &&
                             !fs::exists(dir / "trace");
        if (*test.fault && !refused)
            require(fs::exists(dir / "trace") && get(dir / "trace") == test.fault,
                    "fault did not fire");
        const bool exists = fs::exists(fs::symlink_status(dst));
        if (fifoDst) require(fs::is_fifo(fs::symlink_status(dst)), "destination FIFO changed");
        else if (exists)
        {
            const auto bytes = get(dst);
            std::cout << " dst=" << bytes.size() << "B";
            if (test.expected == 12)
                require(fs::equivalent(src, dst) && bytes == data, "hard link changed");
            else if (test.expected == 4 || test.expected == 6)
            {
                // A safe rollback is also valid. A partial copy must be the exact prefix.
                require(bytes == old || bytes == data.substr(0, 37), "unexpected destination bytes");
                if (test.name.starts_with("proposed_"))
                    require(bytes == old, "old destination lost");
            }
            else if ((test.expected == 0 && result.code == 0) || test.expected == 7)
                require(bytes == data, "incomplete copy");
            else if (!missing) require(bytes == old, "destination changed");
        }
        else require(missing, "destination disappeared");

        if (refused)
        {
            require(error.contains("dst.bin"), "missing FIFO refusal path");
            std::cout << " FIFO refused before write";
            return;
        }
        if (test.expected == -1)
        {
            if (result.timeout) require(!broken, "blocked with reader present");
            else if (result.signal) require(broken && result.signal == SIGPIPE, "unexpected signal");
            else require(result.code != 0 && !error.empty(), "expected diagnostic on refusal");
            return;
        }
        require(result.code == test.expected, "unexpected termination or exit code");
        if (missing) require(!exists, "failed preparation left destination");
        if (test.expected == 0)
        {
            require(error.empty(), "unexpected error on retry");
            return;
        }
        require(!get(dir / "out").contains("success"), "reported success on failure");
        std::ranges::transform(error, error.begin(), [](unsigned char c) { return std::tolower(c); });
        if (test.expected == 12)
        {
            require(error.contains("same file") || error.contains("identical"),
                    "missing same-file explanation");
            return;
        }
        require(error.contains(test.file), "missing affected path");
        require(error.contains(test.operation) ||
                (test.operation == "metadata" && error.contains("stat")), "missing operation");
        if (test.name.starts_with("diagnose_"))
            require(error.contains("input/output error") || error.contains("eio"),
                    "missing EIO explanation");
    }
}

int main(int argc, char** argv)
{
    try
    {
        require(argc == 3, "usage: ReviewReliabilityTests <FileCopy> <case-name>");
        const auto test = std::ranges::find(cases, argv[2], &Case::name);
        require(test != std::end(cases), "unknown case");
        std::cout << test->name << std::flush;
        check(fs::canonical(argv[1]), *test);
        std::cout << (test->expected == -1 ? " OBSERVED\n" : " PASS\n");
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cout << " FAIL: " << e.what() << '\n';
        return 1;
    }
}
