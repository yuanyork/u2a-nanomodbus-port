cmake_minimum_required(VERSION 3.16)
project(u2a_nanomodbus_port C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_library(u2a_nanomodbus_port STATIC
    third_party/nanomodbus/nanomodbus.c
    src/u2a_nmbs_port.c
)

target_include_directories(u2a_nanomodbus_port PUBLIC
    third_party/nanomodbus
    include
)

add_executable(test_u2a_nmbs_port
    tests/test_u2a_nmbs_port.c
)

target_link_libraries(test_u2a_nmbs_port PRIVATE
    u2a_nanomodbus_port
)

enable_testing()
add_test(NAME u2a_nmbs_port COMMAND test_u2a_nmbs_port)
