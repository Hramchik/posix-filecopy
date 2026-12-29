# FileCopy

A small C++23 project I wrote to learn how file copying works on Linux using POSIX system calls. It copies one file at a time, reads in chunks, and handles partial writes.

## Build and run

Requirements: Clang, CMake 4.2 or newer, and Ninja.

```sh
cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
cmake --build build/release
./build/release/bin/FileCopy source.txt copy.txt
```

If the destination exists, enter `y` or `Y` to overwrite it. Press Enter to cancel. The program also checks whether the source and destination refer to the same file.

## Known limitations

- Interrupted reads and writes (`EINTR`) are not retried.
- Errors from `close()` are not checked.
- Changing the destination after the file check can lead to incorrect overwriting.
