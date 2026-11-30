cmake_minimum_required(VERSION 3.21)

if(CMAKE_HOST_APPLE AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET
                    AND NOT DEFINED ENV{MACOSX_DEPLOYMENT_TARGET})
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")
endif()

project(filedialogbridge VERSION 0.1.0 LANGUAGES C)

if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    if(CMAKE_OSX_DEPLOYMENT_TARGET AND CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS "11.0")
        message(FATAL_ERROR "libfiledialogbridge requires macOS 11 or later")
    endif()
    enable_language(OBJC)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(FILEDIALOGBRIDGE_GIO REQUIRED IMPORTED_TARGET gio-2.0>=2.58)
elseif(NOT CMAKE_SYSTEM_NAME STREQUAL "Windows")
    message(FATAL_ERROR "libfiledialogbridge supports macOS, Windows, and Linux")
endif()

include(CTest)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

option(FILEDIALOGBRIDGE_BUILD_EXAMPLE "Build the macOS sample app" ${PROJECT_IS_TOP_LEVEL})

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_OBJC_STANDARD 17)
set(CMAKE_OBJC_STANDARD_REQUIRED ON)
set(CMAKE_OBJC_EXTENSIONS OFF)

add_library(filedialogbridge src/request.c)
add_library(filedialogbridge::filedialogbridge ALIAS filedialogbridge)
target_compile_options(filedialogbridge PRIVATE $<$<COMPILE_LANGUAGE:OBJC>:-fobjc-arc>)
set_target_properties(filedialogbridge PROPERTIES
    C_VISIBILITY_PRESET hidden
    OBJC_VISIBILITY_PRESET hidden
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
)
target_include_directories(filedialogbridge PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    target_sources(filedialogbridge PRIVATE src/macos.m)
    target_link_libraries(filedialogbridge PRIVATE "-framework AppKit" "-framework UniformTypeIdentifiers")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    target_sources(filedialogbridge PRIVATE src/windows.c)
    target_compile_definitions(filedialogbridge PRIVATE _WIN32_WINNT=0x0a00)
    target_link_libraries(filedialogbridge PRIVATE ole32 uuid shell32 user32 comctl32)
    if(BUILD_SHARED_LIBS)
        target_compile_definitions(filedialogbridge
            PRIVATE FILEDIALOGBRIDGE_EXPORTS
            INTERFACE FILEDIALOGBRIDGE_IMPORTS)
    endif()
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(filedialogbridge PRIVATE src/linux.c)
    target_link_libraries(filedialogbridge PRIVATE PkgConfig::FILEDIALOGBRIDGE_GIO)
endif()

if(FILEDIALOGBRIDGE_BUILD_EXAMPLE AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    add_executable(filedialogbridge-example MACOSX_BUNDLE examples/macos/main.m)
    target_compile_options(filedialogbridge-example PRIVATE -fobjc-arc)
    target_link_libraries(filedialogbridge-example PRIVATE
        filedialogbridge::filedialogbridge "-framework AppKit")
    set_target_properties(filedialogbridge-example PROPERTIES
        MACOSX_BUNDLE_GUI_IDENTIFIER org.dolphilia.filedialogbridge-example
        MACOSX_BUNDLE_BUNDLE_NAME "libfiledialogbridge Example")
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

set(package_directory "${CMAKE_INSTALL_LIBDIR}/cmake/filedialogbridge")
get_target_property(filedialogbridge_library_type filedialogbridge TYPE)
configure_package_config_file(cmake/filedialogbridgeConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/filedialogbridgeConfig.cmake"
    INSTALL_DESTINATION "${package_directory}")
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/filedialogbridgeConfigVersion.cmake"
    COMPATIBILITY SameMinorVersion)
install(TARGETS filedialogbridge EXPORT filedialogbridgeTargets)
install(DIRECTORY include/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(EXPORT filedialogbridgeTargets
    NAMESPACE filedialogbridge::
    DESTINATION "${package_directory}")
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/filedialogbridgeConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/filedialogbridgeConfigVersion.cmake"
    DESTINATION "${package_directory}")
