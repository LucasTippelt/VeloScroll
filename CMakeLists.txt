cmake_minimum_required(VERSION 3.16)
project(veloscroll VERSION 2.1.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wextra -Wpedantic")

find_package(Threads REQUIRED)

# GoogleTest: use the system copy if present, else fetch it (already cached under build/_deps).
find_package(GTest QUIET)
if(NOT GTest_FOUND)
    include(FetchContent)
    FetchContent_Declare(
        googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
    )
    FetchContent_MakeAvailable(googletest)
endif()

# --- shared library: all common (non-program) sources -------------------------------
add_library(veloscroll_common STATIC
    src/common/value.cpp
    src/common/ini_parser.cpp
    src/common/config.cpp
    src/common/evdev.cpp
    src/common/backup.cpp
    src/common/logging.cpp
)
target_include_directories(veloscroll_common PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/common
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# --- per-program non-main sources (shared by the binary and the test target) --------
# The state/distance feed writers and latency math live in the common lib (config.cpp);
# the daemon sources are just the thread loops + entry point.
set(VELOSCROLL_DAEMON_SRC
    src/daemon/ticker.cpp
    src/daemon/run.cpp
    src/daemon/supervisor.cpp
)
set(VELOSCROLL_SEED_SRC
    src/seed/backend.cpp
    src/seed/sysfs.cpp
    src/seed/kde_plasma.cpp
)
set(VELOSCROLL_TUNING_SRC
    src/tuning/state_machine.cpp
    src/tuning/poller.cpp
    src/tuning/gauge.cpp
)
set(VELOSCROLL_LISTDEV_SRC
    src/listdev/listdev.cpp
)
set(VELOSCROLL_LISTBTN_SRC
    src/listbtn/listbtn.cpp
)

# --- the five program binaries (each = its main + its non-main sources) -------------
# (the preset stays Python: veloscroll_preset.py, run via python3 — plan decision 8)
add_executable(veloscroll src/daemon/main.cpp ${VELOSCROLL_DAEMON_SRC})
target_link_libraries(veloscroll veloscroll_common Threads::Threads)

add_executable(veloscroll_seed src/seed/main.cpp ${VELOSCROLL_SEED_SRC})
target_link_libraries(veloscroll_seed veloscroll_common Threads::Threads)

add_executable(veloscroll_tuning_helper src/tuning/main.cpp ${VELOSCROLL_TUNING_SRC})
target_link_libraries(veloscroll_tuning_helper veloscroll_common Threads::Threads)

add_executable(ListDeviceNames src/listdev/main.cpp ${VELOSCROLL_LISTDEV_SRC})
target_link_libraries(ListDeviceNames veloscroll_common Threads::Threads)

add_executable(ListButtonPresses src/listbtn/main.cpp ${VELOSCROLL_LISTBTN_SRC})
target_link_libraries(ListButtonPresses veloscroll_common Threads::Threads)

# --- dev-only test probe (startup-matrix e2e tier) ----------------------------------
add_executable(veloscroll-probe tests/probe.cpp)
target_link_libraries(veloscroll-probe veloscroll_common Threads::Threads)

# --- test executable: common lib + every non-main program source + the gtest ports ---
enable_testing()
file(GLOB VELOSCROLL_TEST_SRC ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_*.cpp)
add_executable(veloscroll-tests
    tests/main.cpp
    ${VELOSCROLL_TEST_SRC}
    ${VELOSCROLL_DAEMON_SRC}
    ${VELOSCROLL_SEED_SRC}
    ${VELOSCROLL_TUNING_SRC}
    ${VELOSCROLL_LISTDEV_SRC}
    ${VELOSCROLL_LISTBTN_SRC}
)
target_link_libraries(veloscroll-tests veloscroll_common GTest::gtest GTest::gtest_main Threads::Threads)
target_compile_definitions(veloscroll-tests PRIVATE
    VELOSCROLL_PROBE_PATH="${CMAKE_BINARY_DIR}/veloscroll-probe"
    VELOSCROLL_DAEMON_PATH="${CMAKE_BINARY_DIR}/veloscroll"
    VELOSCROLL_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
)
add_test(NAME veloscroll-tests COMMAND veloscroll-tests)

# --- dev-only benchmark harness (never installed) -----------------------------------
add_executable(veloscroll-bench
    bench/main.cpp
    bench/benchmark.cpp
    bench/device.cpp
    bench/workload.cpp
)
target_link_libraries(veloscroll-bench veloscroll_common Threads::Threads)
target_include_directories(veloscroll-bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# --- install ------------------------------------------------------------------------
install(TARGETS veloscroll veloscroll_seed veloscroll_tuning_helper ListDeviceNames ListButtonPresses
    RUNTIME DESTINATION /usr/lib/veloscroll
)
install(FILES veloscroll.service DESTINATION /etc/systemd/system)
install(DIRECTORY docs/ DESTINATION /usr/share/doc/veloscroll PATTERN "*.md")
install(DIRECTORY docs-desktop/ DESTINATION /usr/share/doc/veloscroll PATTERN "*.md")
