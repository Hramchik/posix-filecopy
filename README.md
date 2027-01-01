# FileCopy

A small C++23 project I wrote to learn how file copying works on Linux using POSIX system calls. It copies one file at a time in 64 KiB chunks, handles partial writes, and retries interrupted reads and writes.

## Build and run

Requirements: Clang, CMake 4.2 or newer, and Ninja.

```sh
cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
cmake --build build/release
./build/release/bin/FileCopy source.txt copy.txt
```

The program first attempts exclusive destination creation using `O_CREAT | O_EXCL`. If the destination already exists, enter `y` or `Y` to overwrite it, or press Enter to cancel. It compares device and inode numbers before truncating a regular destination file, rejecting copies onto the source itself and detecting changes to the destination's identity during confirmation.

## Tests

The test suite was written with AI assistance to verify normal, boundary, and error cases, while I learn to design and maintain tests independently.

Build and run all registered CTest cases as a normal user, not as root:

```sh
cmake --build build/release
ctest --test-dir build/release --output-on-failure
```

The default suite contains 78 individually registered cases: 52 original cases, 8 data-safety regressions, 15 reliability cases, and 3 observational cases for FIFOs and SIGPIPE. Tests use temporary files, check file contents and side effects, and inject system call failures. The observational cases record current behavior rather than require a new policy.

To run only review regressions and observations:

```sh
ctest --test-dir build/release -L review --output-on-failure
```

The original 52 cases can also be run directly with `./build/release/test/FileCopyTests ./build/release/bin/FileCopy`. Four additional proposed policy tests can be enabled by configuring CMake with `-DFILECOPY_ENABLE_PROPOSED_TESTS=ON`; they are not required by the current contract.

### Sanitizers

```sh
cmake -S . -B build/sanitizers -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined"
cmake --build build/sanitizers
ctest --test-dir build/sanitizers --output-on-failure
```

In CLion, select the Sanitizers build profile and the All CTest run configuration.

Latest recorded run (2027-01-01, ASan/UBSan): **59/78 passed, 19 failed**. The three destination-race regression cases passed. No sanitizer diagnostics appeared in the supplied test output. The remaining failures are tracked below; this is a work in progress.

## Known limitations

- Overwrite confirmation is not fully atomic: the identity comparison does not pin the original inode, and pathname changes remain possible.
- A dangling destination symlink is currently rejected rather than creating its missing target.
- Copying a directory to an existing file can truncate the destination before reading fails.
- Copying with closed stdin or to stdout can affect destination data.
- A failure during copying can leave an incomplete destination file.

## TODO

### Data safety (confirmed by review)

- [x] Use exclusive creation to avoid silently overwriting a newly appeared destination.
- [x] Detect destination replacement during overwrite confirmation in the existing regression scenarios.
- [ ] Harden destination identity handling against inode reuse and further pathname races.
- [ ] Handle dangling destination symlinks safely (preserve exclusive creation and resolve relative targets correctly).
- [ ] Reject a directory as the source before opening or truncating the destination.
- [ ] Prevent a closed stdin from being reused as the source descriptor and accidentally confirming an overwrite.
- [ ] Keep program messages out of copied data when the destination is stdout or the output is redirected.

### Reliability and cleanup

- [ ] Decide how to preserve existing destination data if reading or writing fails, and avoid leaving empty files after failed preparation.
- [ ] Define how special files (especially FIFOs) should be handled; check blocking and SIGPIPE behavior.
- [ ] Review EINTR handling for other system calls, including open, fstat, and ftruncate.
- [ ] Report why same-file copies are rejected and provide clearer system error diagnostics with errno/strerror, including close failures.
- [ ] Refactor descriptor ownership with RAII and separate file preparation, copying, and cleanup.
- [ ] Remove redundant assignments and resolve compiler warnings.

### Tests

- [x] Add regression cases for existing destinations with directory sources, closed stdin, destination replacement/creation races, and stdout data integrity.
- [x] Verify file contents and preservation of the source and destination on failure, not just exit codes.
- [x] Observe FIFO/SIGPIPE behavior without inheriting an ignored SIGPIPE from the test runner.
- [x] Build the two new fault-injection libraries with CMake.
- [ ] Migrate the original fault-injection library to a single CMake build.
- [ ] Add further symlink regression cases (relative and absolute targets, truncation, and concurrent replacement).
- [ ] Pass all default regression tests and decide the proposed policies.
