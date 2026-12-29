# FileCopy

A small C++23 project I wrote to learn how file copying works on Linux using POSIX system calls. It copies one file at a time, reads in chunks, handles partial writes, and retries interrupted reads and writes.

## Build and run

Requirements: Clang, CMake 4.2 or newer, and Ninja.

```sh
cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
cmake --build build/release
./build/release/bin/FileCopy source.txt copy.txt
```

If the destination exists, enter `y` or `Y` to overwrite it. Press Enter to cancel. The program checks the identities of the opened files before truncating the destination, so it does not truncate its own source.

## Tests

The test suite was written by AI to verify program correctness and cover normal, edge, and error cases, as comprehensive test design is still a learning goal.

The test executable is built by CMake alongside FileCopy. Run it from the project root:

```sh
cmake --build build/release
./build/release/test/FileCopyTests ./build/release/bin/FileCopy
```

Alternatively, run the 52 individual test cases with CTest:

```sh
ctest --test-dir build/release --output-on-failure
```

You can rerun only failed cases with `ctest --test-dir build/release --rerun-failed --output-on-failure`. You can also pass the Debug executable. The tests use temporary files and simulate short I/O operations and system call failures. Run them as a normal user, not as root.

Current test result: 52/52 passed.

## Known limitations

- The overwrite confirmation is not atomic; the destination may still be replaced with a different file before it is opened.
- A failure during copying can leave an incomplete destination file.
