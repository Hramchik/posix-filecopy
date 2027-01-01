// Linux integration tests. Run: ReviewDataTests <path-to-FileCopy> <case-name>
// Build libreview_data_race.so beside this runner for race_create_destination.
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <fcntl.h>
#include <sys/inotify.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace
{
    constexpr std::array<std::string_view, 8> cases{
        "directory_source_existing_destination", "closed_stdin_y", "closed_stdin_n",
        "race_create_destination", "race_replace_destination_regular",
        "dev_stdout_pipe", "stdout_redirected_to_destination", "prepare_destination_directory"
    };

    void require(bool ok, const std::string& reason)
    {
        if (!ok) throw std::runtime_error(reason);
    }

    struct TempDirectory
    {
        char path[64] = "/tmp/filecopy-review-data-test-XXXXXX";

        TempDirectory() { require(mkdtemp(path) != nullptr, "mkdtemp failed"); }
        TempDirectory(const TempDirectory&) = delete;
        TempDirectory& operator=(const TempDirectory&) = delete;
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
        require(out.good(), "cannot write " + path.string());
    }

    std::string get(const fs::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        require(in.good(), "cannot read " + path.string());
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }

    // Always reap the child, including on timeout or a failed fixture operation.
    struct Child
    {
        pid_t pid;
        ~Child()
        {
            if (pid > 0)
            {
                kill(pid, SIGKILL);
                while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
            }
        }
    };

    void redirect(int fd, int target)
    {
        if (fd < 0 || dup2(fd, target) < 0) _exit(125);
        if (fd != target) close(fd);
    }

    bool prompt(const std::string& messages)
    {
        return messages.contains("y/N") || messages.contains("overwrite");
    }

    void run(const fs::path& binary, std::string_view name, const fs::path& dir)
    {
        const bool directory = name == "directory_source_existing_destination";
        const bool closed = name.starts_with("closed_stdin_");
        const bool create = name == "race_create_destination";
        const bool replace = name == "race_replace_destination_regular";
        const bool stream = name == "dev_stdout_pipe";
        const bool redirected = name == "stdout_redirected_to_destination";
        const bool prepare = name == "prepare_destination_directory";
        const auto src = dir / "src.bin";
        const auto dst = dir / "dst.bin";
        const auto injector = fs::read_symlink("/proc/self/exe").parent_path() /
                              "libreview_data_race.so";
        const std::string data = std::string(name == "closed_stdin_n" ? "n\n" : "y\n") +
                                 std::string(211, '\0') + "binary tail";
        const std::string old = "original destination\n";
        const std::string incoming = "new unconfirmed destination\n";

        if (directory) fs::create_directory(src);
        put(directory ? src / "keep" : src, data);
        if (prepare) fs::create_directory(dst);
        if (!create && !stream) put(prepare ? dst / "keep" : dst, old);
        if (create || replace) put(dir / "incoming.bin", incoming);
        if (create) require(fs::is_regular_file(injector), "missing " + injector.string());
        put(dir / "out", "");
        put(dir / "err", "");

        // A source beginning with n can accidentally cancel the operation.
        // Observe actual reads before the test itself checks the file contents.
        int watch = -1;
        if (closed)
        {
            watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
            require(watch >= 0 && inotify_add_watch(watch, src.c_str(), IN_ACCESS) >= 0,
                    "cannot monitor source reads");
        }

        int input[2], output[2];
        require(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, input) == 0 &&
                pipe2(output, O_CLOEXEC | O_NONBLOCK) == 0, "cannot create channels");
        Child child{fork()};
        require(child.pid >= 0, "fork failed");
        if (child.pid == 0)
        {
            const rlimit limit{1024 * 1024, 1024 * 1024};
            if (chdir(dir.c_str()) || setrlimit(RLIMIT_FSIZE, &limit)) _exit(125);
            redirect(input[1], STDIN_FILENO);
            // Model shell redirection > dst.bin. The shell truncates before exec.
            redirect(stream ? output[1] : open(redirected ? "dst.bin" : "out",
                                               O_WRONLY | O_TRUNC), STDOUT_FILENO);
            redirect(open("err", O_WRONLY | O_TRUNC), STDERR_FILENO);
            if (closed) close(STDIN_FILENO);
            if (create && (setenv("LD_PRELOAD", injector.c_str(), 1) ||
                           setenv("FILECOPY_REVIEW_CREATE", "1", 1))) _exit(125);
            execl(binary.c_str(), binary.c_str(), "src.bin", stream ? "/dev/stdout" : "dst.bin",
                  static_cast<char*>(nullptr));
            _exit(126);
        }
        close(input[1]);
        close(output[1]);
        auto answer = [&](const char* line)
        {
            const auto sent = send(input[0], line, 2, MSG_NOSIGNAL);
            require(sent == 2 || (sent == -1 && errno == EPIPE), "cannot send answer");
            close(input[0]); // EOF cancels any further prompt
        };
        if (closed) close(input[0]);
        else if (!replace) answer(create ? "n\n" : "y\n");

        const auto deadline = std::chrono::steady_clock::now() + 4s;
        bool swapped = false;
        int status = 0;
        while (true)
        {
            const auto result = waitpid(child.pid, &status, WNOHANG);
            if (result == child.pid)
            {
                child.pid = -1;
                break;
            }
            require(result >= 0 || errno == EINTR, "waitpid failed");
            require(std::chrono::steady_clock::now() < deadline, "timeout waiting for FileCopy");
            if (replace && !swapped && prompt(get(dir / "out") + get(dir / "err")))
            {
                fs::create_hard_link(dst, dir / "original.bin");
                fs::rename(dir / "incoming.bin", dst);
                swapped = true;
                answer("y\n");
            }
            std::this_thread::sleep_for(5ms);
        }
        require(WIFEXITED(status), "abnormal termination, wait status=" + std::to_string(status));
        const int code = WEXITSTATUS(status);
        require(code < 125, "child setup or exec failed");
        bool accessed = false;
        if (closed)
        {
            inotify_event event{};
            const auto count = read(watch, &event, sizeof(event));
            accessed = count == sizeof(event) && (event.mask & IN_ACCESS);
            require(accessed || (count < 0 && errno == EAGAIN), "unexpected inotify result");
            close(watch);
        }

        const auto messages = get(dir / "out") + get(dir / "err");
        std::cout << "exit=" << code << " separate_prompt=" << prompt(messages);
        if (closed) std::cout << " source_read=" << accessed;
        require(fs::is_regular_file(fs::symlink_status(directory ? src / "keep" : src)) &&
                get(directory ? src / "keep" : src) == data, "source changed");
        if (stream || redirected)
        {
            std::string copied;
            if (stream)
            {
                // A correct copy fits into one pipe buffer. No writers remain.
                char buffer[4096];
                const auto n = read(output[0], buffer, sizeof(buffer));
                require(n >= 0, "stdout pipe read failed");
                copied.assign(buffer, n);
            }
            else
            {
                require(fs::is_regular_file(fs::symlink_status(dst)), "lost regular destination");
                copied = get(dst);
            }
            std::cout << " bytes=" << copied.size() << "/" << data.size()
                      << " embedded_prompt=" << prompt(copied)
                      << " embedded_success=" << copied.contains("success");
            require(code == 0 && copied == data, "expected exact binary copy");
            require(prompt(messages), "missing overwrite prompt outside data");
            return;
        }
        if (create)
        {
            require(fs::exists(dir / "published"), "destination creation race was not injected");
            require(fs::equivalent(dir / "published", dst), "new destination was replaced");
        }
        if (replace)
        {
            require(swapped, "no prompt before replacement");
            require(get(dir / "original.bin") == old, "original changed");
        }
        require(fs::is_regular_file(fs::symlink_status(prepare ? dst / "keep" : dst)),
                "lost destination data file");
        const auto actual = get(prepare ? dst / "keep" : dst);
        const auto& expected = create || replace ? incoming : old;
        std::cout << " dest_bytes=" << actual.size() << "/" << expected.size();
        if (directory || prepare)
            std::cout << " file_diagnostic=" << messages.contains(prepare ? "dst.bin" : "src.bin");
        require(actual == expected, "destination changed");
        require(!accessed, "read source as stdin");
        require(code != 0 && !messages.contains("success"), "reported success");
        if (directory || prepare)
        {
            require(messages.contains(prepare ? "dst.bin" : "src.bin") ||
                    messages.contains("directory"), "missing file diagnostic");
            if (prepare) require(code == 3, "expected open error");
        }
        else
        {
            require(messages.contains("Cancel") || messages.contains("cancel") ||
                    messages.contains("error") || messages.contains("Error") ||
                    messages.contains("changed") || messages.contains("exists") ||
                    messages.contains("stdin"), "missing refusal diagnostic");
            if (code == 8) require(prompt(messages) || (closed && messages.contains("stdin")), "cancelled without prompt or stdin diagnostic");
        }
    }
}

int main(int argc, char** argv)
{
    if (argc != 3 || !std::ranges::contains(cases, std::string_view(argv[2])))
    {
        std::cerr << "Usage: ReviewDataTests <path-to-FileCopy> <case-name>\n";
        return 1;
    }
    std::cout << argv[2] << " ";
    try
    {
        TempDirectory dir;
        run(fs::canonical(argv[1]), argv[2], dir.path);
        std::cout << " PASS\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cout << " FAIL " << e.what() << '\n';
        return 1;
    }
}
