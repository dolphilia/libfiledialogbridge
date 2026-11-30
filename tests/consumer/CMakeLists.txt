cmake_minimum_required(VERSION 3.21)
project(filedialogbridge_consumer LANGUAGES C CXX)

find_package(filedialogbridge CONFIG REQUIRED)
enable_testing()

add_executable(consumer-c99 main.c)
set_target_properties(consumer-c99 PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_link_libraries(consumer-c99 PRIVATE filedialogbridge::filedialogbridge)
add_test(NAME consumer-c99 COMMAND consumer-c99)

add_executable(consumer-cxx main.cpp)
set_target_properties(consumer-cxx PROPERTIES CXX_STANDARD 11 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO)
target_link_libraries(consumer-cxx PRIVATE filedialogbridge::filedialogbridge)
add_test(NAME consumer-cxx COMMAND consumer-cxx)
