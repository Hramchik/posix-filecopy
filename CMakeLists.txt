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

# Review regression tests: each scenario is an independent CTest entry.
add_executable(ReviewDataTests test/review_data_tests.cpp)
add_library(review_data_race SHARED test/review_data_race.cpp)
target_link_libraries(review_data_race PRIVATE ${CMAKE_DL_LIBS})
add_dependencies(ReviewDataTests review_data_race)

add_executable(ReviewReliabilityTests test/review_reliability_tests.cpp)
add_library(review_reliability_injector SHARED test/review_reliability_injector.cpp)
add_dependencies(ReviewReliabilityTests review_reliability_injector)

set_target_properties(ReviewDataTests ReviewReliabilityTests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test"
)
set_target_properties(review_data_race review_reliability_injector PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test"
)

set(FILECOPY_REVIEW_DATA_CASES
    directory_source_existing_destination
    closed_stdin_y
    closed_stdin_n
    race_create_destination
    race_replace_destination_regular
    dev_stdout_pipe
    stdout_redirected_to_destination
    prepare_destination_directory
)
foreach(test_case IN LISTS FILECOPY_REVIEW_DATA_CASES)
    add_test(NAME ${test_case} COMMAND ReviewDataTests $<TARGET_FILE:FileCopy> ${test_case})
    set_tests_properties(${test_case} PROPERTIES TIMEOUT 10 LABELS "review;data")
endforeach()

set(FILECOPY_REVIEW_RELIABILITY_CASES
    eintr_open_source
    eintr_open_destination
    eintr_fstat_source
    eintr_fstat_destination
    eintr_ftruncate
    diagnose_open_source
    diagnose_open_destination
    diagnose_fstat_source
    diagnose_fstat_destination
    diagnose_ftruncate
    diagnose_close_source
    diagnose_close_destination
    diagnose_same_file
    read_eio_state
    write_eio_state
)
foreach(test_case IN LISTS FILECOPY_REVIEW_RELIABILITY_CASES)
    add_test(NAME ${test_case} COMMAND ReviewReliabilityTests $<TARGET_FILE:FileCopy> ${test_case})
    set_tests_properties(${test_case} PROPERTIES TIMEOUT 10 LABELS "review;reliability")
endforeach()

# These cases record behavior without imposing a new FIFO/SIGPIPE contract.
foreach(test_case IN ITEMS observe_fifo_source observe_fifo_destination observe_sigpipe)
    add_test(NAME ${test_case} COMMAND ReviewReliabilityTests $<TARGET_FILE:FileCopy> ${test_case})
    set_tests_properties(${test_case} PROPERTIES TIMEOUT 10 LABELS "review;observation")
endforeach()

option(FILECOPY_ENABLE_PROPOSED_TESTS "Enable proposed data-preservation and SIGPIPE policies" OFF)
if(FILECOPY_ENABLE_PROPOSED_TESTS)
    foreach(test_case IN ITEMS proposed_preserve_read proposed_preserve_write proposed_cleanup_prepare proposed_handle_sigpipe)
        add_test(NAME ${test_case} COMMAND ReviewReliabilityTests $<TARGET_FILE:FileCopy> ${test_case})
        set_tests_properties(${test_case} PROPERTIES TIMEOUT 10 LABELS "review;proposed")
    endforeach()
endif()
