// Linux, single-threaded FileCopy. Only intercept the two named fixtures.
#include <algorithm>
#include <cerrno>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace
{
    int source = -1;
    int destination = -1;
    bool injected = false;
    size_t remaining = 37;

    bool mode(const char* name)
    {
        const char* value = std::getenv("REVIEW_FAULT");
        return value && std::strcmp(value, name) == 0;
    }

    // Keep proof of injection separate from FileCopy's diagnostics.
    bool trigger(const char* name, int error)
    {
        if (injected || !mode(name)) return false;
        injected = true;
        const int trace = static_cast<int>(syscall(SYS_openat, AT_FDCWD, "trace",
                                                   O_CREAT | O_EXCL | O_WRONLY, 0600));
        if (trace < 0 || syscall(SYS_write, trace, name, std::strlen(name)) < 0)
            _exit(125);
        syscall(SYS_close, trace);
        errno = error;
        return true;
    }

    bool fail(const char* operation)
    {
        const char* value = std::getenv("REVIEW_FAULT");
        if (!value) return false;
        if (std::strcmp(value, operation) == 0) return trigger(operation, EIO);
        if (std::strncmp(value, "eintr_", 6) == 0 && std::strcmp(value + 6, operation) == 0)
            return trigger(value, EINTR);
        return false;
    }
}

extern "C" int open(const char* path, int flags, ...)
{
    mode_t permissions = 0;
    if ((flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE)
    {
        va_list args;
        va_start(args, flags);
        permissions = va_arg(args, mode_t);
        va_end(args);
    }
    const bool src = std::strcmp(path, "src.bin") == 0;
    const bool dst = std::strcmp(path, "dst.bin") == 0;
    if ((src && fail("open_source")) || (dst && fail("open_destination"))) return -1;

    const int fd = static_cast<int>(syscall(SYS_openat, AT_FDCWD, path, flags, permissions));
    if (src) source = fd;
    if (dst) destination = fd;
    return fd;
}

extern "C" int fstat(int fd, struct stat* info) noexcept
{
    if ((fd == source && fail("fstat_source")) ||
        (fd == destination && fail("fstat_destination"))) return -1;
    return static_cast<int>(syscall(SYS_fstat, fd, info));
}

extern "C" int ftruncate(int fd, off_t length) noexcept
{
    if (fd == destination && fail("ftruncate")) return -1;
    return static_cast<int>(syscall(SYS_ftruncate, fd, length));
}

extern "C" int close(int fd)
{
    const int result = static_cast<int>(syscall(SYS_close, fd));
    // Linux releases the descriptor even on a delayed I/O error.
    if (fd == source)
    {
        source = -1;
        if (fail("close_source")) return -1;
    }
    if (fd == destination)
    {
        destination = -1;
        if (fail("close_destination")) return -1;
    }
    return result;
}

extern "C" ssize_t read(int fd, void* data, size_t count)
{
    if (fd != source || !mode("read")) return syscall(SYS_read, fd, data, count);
    if (!remaining && trigger("read", EIO)) return -1;
    const auto n = syscall(SYS_read, fd, data, std::min(count, remaining));
    if (n > 0) remaining -= n;
    return n;
}

extern "C" ssize_t write(int fd, const void* data, size_t count)
{
    if (fd == destination && trigger("broken_fifo", 0))
    {
        // The child's inherited reader is the only one. Let the kernel deliver SIGPIPE.
        const char* reader = std::getenv("REVIEW_READER");
        if (!reader || syscall(SYS_close, std::atoi(reader)) != 0) _exit(125);
    }
    if (fd != destination || !mode("write")) return syscall(SYS_write, fd, data, count);
    if (!remaining && trigger("write", EIO)) return -1;
    const auto n = syscall(SYS_write, fd, data, std::min(count, remaining));
    if (n > 0) remaining -= n;
    return n;
}
