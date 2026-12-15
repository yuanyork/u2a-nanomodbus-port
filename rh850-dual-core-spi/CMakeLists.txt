cmake_minimum_required(VERSION 3.16)
project(rh850_dual_core_spi LANGUAGES C CXX)

add_library(eeprom_driver src/shared_spi.c src/eeprom.c ports/host/spi_bus_lock.c)
target_include_directories(eeprom_driver PUBLIC include PRIVATE src)
set_target_properties(eeprom_driver PROPERTIES
    C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)

find_package(Threads REQUIRED)
add_executable(dual_core_demo examples/host_demo.cpp)
target_include_directories(dual_core_demo PRIVATE src)
target_link_libraries(dual_core_demo PRIVATE eeprom_driver Threads::Threads)
set_target_properties(dual_core_demo PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO)

foreach(target eeprom_driver dual_core_demo)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()

enable_testing()
add_executable(queue_test bsp_queue/test_queue.c bsp_queue/e2_queue.c ports/host/spi_bus_lock.c)
target_include_directories(queue_test PRIVATE src)
target_compile_features(queue_test PRIVATE c_std_11)
add_test(NAME queue_test COMMAND queue_test)
foreach(pe IN ITEMS 0 1)
    add_library(adapter_pe${pe} OBJECT bsp_queue/user_e2.c)
    target_include_directories(adapter_pe${pe} PRIVATE src bsp_queue/tests)
    target_compile_definitions(adapter_pe${pe} PRIVATE
        E2_PE=${pe} UserE2=Queue${pe} UserE2_Init=Init${pe})
endforeach()
add_executable(adapter_test bsp_queue/tests/test_adapter.c bsp_queue/e2_queue.c
    ports/host/spi_bus_lock.c)
target_link_libraries(adapter_test PRIVATE adapter_pe0 adapter_pe1)
target_include_directories(adapter_test PRIVATE src bsp_queue)
target_compile_features(adapter_test PRIVATE c_std_11)
add_test(NAME adapter_test COMMAND adapter_test)
set_tests_properties(adapter_test PROPERTIES TIMEOUT 5)
add_test(NAME dual_core_demo COMMAND dual_core_demo)
set_tests_properties(dual_core_demo PROPERTIES TIMEOUT 10)
