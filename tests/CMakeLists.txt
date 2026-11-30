if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    add_executable(filedialogbridge-test-macos macos.m)
    target_compile_options(filedialogbridge-test-macos PRIVATE -fobjc-arc)
    target_link_libraries(filedialogbridge-test-macos PRIVATE
        filedialogbridge::filedialogbridge "-framework AppKit" "-framework UniformTypeIdentifiers")

    foreach(case IN ITEMS rejection results cancel-race late-response restart parent-close)
        add_test(NAME "macos.${case}" COMMAND filedialogbridge-test-macos "${case}")
        set_tests_properties("macos.${case}" PROPERTIES RESOURCE_LOCK windowserver TIMEOUT 20)
    endforeach()
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_program(DBUS_RUN_SESSION dbus-run-session REQUIRED)
    add_executable(filedialogbridge-test-linux linux.c)
    target_link_libraries(filedialogbridge-test-linux PRIVATE
        filedialogbridge::filedialogbridge PkgConfig::FILEDIALOGBRIDGE_GIO)
    foreach(case IN ITEMS responses cancellation service-loss)
        add_test(NAME "linux.${case}"
            COMMAND "${DBUS_RUN_SESSION}" "--config-file=${CMAKE_CURRENT_SOURCE_DIR}/dbus.conf"
                -- "$<TARGET_FILE:filedialogbridge-test-linux>" "${case}")
        set_tests_properties("linux.${case}" PROPERTIES TIMEOUT 20)
    endforeach()
elseif(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    add_executable(filedialogbridge-test-windows windows.c)
    target_link_libraries(filedialogbridge-test-windows PRIVATE filedialogbridge::filedialogbridge ole32 user32)
    foreach(case IN ITEMS queued-cancel active-cancel parent-close)
        add_test(NAME "windows.${case}" COMMAND filedialogbridge-test-windows "${case}")
        set_tests_properties("windows.${case}" PROPERTIES RESOURCE_LOCK desktop TIMEOUT 20)
    endforeach()
endif()

if(NOT CMAKE_CROSSCOMPILING)
    add_test(NAME package.c99-and-cxx
        COMMAND "${CMAKE_COMMAND}"
            "-Dlibrary_build=${PROJECT_BINARY_DIR}"
            "-Dconsumer_source=${CMAKE_CURRENT_SOURCE_DIR}/consumer"
            "-Dtest_directory=${CMAKE_CURRENT_BINARY_DIR}/package-$<CONFIG>"
            "-Dconfiguration=$<CONFIG>"
            "-Dinstall_bindir=${CMAKE_INSTALL_BINDIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check-package.cmake")
endif()
