cmake_minimum_required(VERSION 4.2)
project(FileCopy)

set(CMAKE_CXX_STANDARD 23)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

add_executable(FileCopy main.cpp)

add_executable(FileCopyTests test/tests.cpp)
set_target_properties(FileCopyTests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test"
)

enable_testing()
set(FILECOPY_TEST_CASES
    no_args
    one_arg
    extra_arg
    missing_source
    missing_source_existing_dest
    copy_0
    copy_1
    copy_65535
    copy_65536
    copy_65537
    copy_131072
    copy_1048579
    copy_8388611
    overwrite_yes
    overwrite_uppercase_yes
    overwrite_no
    overwrite_uppercase_no
    overwrite_empty
    overwrite_invalid
    overwrite_stdin_eof
    same_path
    same_relative_path
    same_hardlink
    same_symlink
    missing_parent
    parent_not_directory
    symlink_loop
    permission_stat_denied
    unreadable_source
    readonly_destination
    writeonly_destination_no
    directory_as_source
    directory_as_destination
    device_full
    device_null
    dangling_destination_symlink
    inject_short_read
    inject_short_write
    inject_read_eintr
    inject_write_eintr
    inject_read_eio
    inject_write_eio
    inject_write_zero
    inject_close_eio
    race_replace_destination_with_source_symlink
    extra_close_source_eio
    extra_both_close_eio
    extra_read_and_close_eio
    extra_write_and_close_eio
    inject_fstat_source_eio
    inject_fstat_destination_eio
    inject_ftruncate_eio
)
foreach(test_case IN LISTS FILECOPY_TEST_CASES)
    add_test(NAME ${test_case} COMMAND FileCopyTests $<TARGET_FILE:FileCopy> ${test_case})
    set_tests_properties(${test_case} PROPERTIES TIMEOUT 45)
endforeach()
