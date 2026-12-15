cmake_minimum_required(VERSION 3.16)
project(rh850_dual_core_spi LANGUAGES C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

enable_testing()
add_library(queue_host src/e2_queue.c tests/spi_bus_lock.c)
target_include_directories(queue_host PUBLIC include src)

foreach(pe IN ITEMS 0 1)
    add_library(adapter_pe${pe} OBJECT src/user_e2.c)
    target_include_directories(adapter_pe${pe} PRIVATE include src tests)
    target_compile_definitions(adapter_pe${pe} PRIVATE
        E2_PE=${pe} UserE2=Queue${pe} UserE2_Init=Init${pe})
endforeach()

add_executable(queue_test tests/test_queue.c)
target_link_libraries(queue_test PRIVATE queue_host)
add_executable(adapter_test tests/test_adapter.c)
target_link_libraries(adapter_test PRIVATE adapter_pe0 adapter_pe1 queue_host)
add_test(NAME queue_test COMMAND queue_test)
add_test(NAME adapter_test COMMAND adapter_test)
set_tests_properties(queue_test adapter_test PROPERTIES TIMEOUT 5)
