// Linux test helper. Loaded only for race_create_destination in a private cwd.
// Publish the prepared file just before the first destination open. This also
// works when FileCopy removes the separate stat check.
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>

extern "C" int open(const char* path, int flags, ...)
{
    using Open = int (*)(const char*, int, ...);
    static auto real_open = reinterpret_cast<Open>(dlsym(RTLD_NEXT, "open"));
    if (!real_open) _exit(125);

    mode_t permissions = 0;
    if ((flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE)
    {
        va_list args;
        va_start(args, flags);
        permissions = va_arg(args, mode_t);
        va_end(args);
    }

    static bool published = false;
    if (!published && std::strcmp(path, "dst.bin") == 0 &&
        std::getenv("FILECOPY_REVIEW_CREATE"))
    {
        if (link("incoming.bin", "dst.bin") != 0) _exit(125);
        if (link("incoming.bin", "published") != 0) _exit(125);
        published = true;
    }

    if ((flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE)
        return real_open(path, flags, permissions);
    return real_open(path, flags);
}
