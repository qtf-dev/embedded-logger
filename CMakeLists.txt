cmake_minimum_required(VERSION 3.14)
project(embedded_logger C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(LOG_BUILD_TESTS "Build embedded-logger unit tests" ON)
set(RING_BUFFER_DIR "" CACHE PATH "Optional path to local embedded-ring-buffer repository")

# -------------------------------------------------------------------------
# 依赖解析：embedded-ring-buffer
# 优先级：1) 父工程已有 ring_buffer 目标  2) RING_BUFFER_DIR 或同级 ../RingBuffer
#         3) 通过 CMake FetchContent 自动拉取远端仓库
# -------------------------------------------------------------------------
if(NOT TARGET ring_buffer)
    if(RING_BUFFER_DIR AND EXISTS "${RING_BUFFER_DIR}/CMakeLists.txt")
        set(RB_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        add_subdirectory("${RING_BUFFER_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/deps/ring_buffer")
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../RingBuffer/CMakeLists.txt")
        set(RB_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../RingBuffer" "${CMAKE_CURRENT_BINARY_DIR}/deps/ring_buffer")
    else()
        include(FetchContent)
        set(RB_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(
            ring_buffer
            GIT_REPOSITORY https://github.com/qtf-dev/embedded-ring-buffer.git
            GIT_TAG        main
        )
        FetchContent_MakeAvailable(ring_buffer)
    endif()
endif()

add_library(embedded_logger STATIC
    src/log_fmt.c
    src/log_port.c
    src/log_channel.c
    src/log.c
)

target_include_directories(embedded_logger
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/inc>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(embedded_logger
    PUBLIC
        ring_buffer
)

if(MSVC)
    target_compile_options(embedded_logger PRIVATE /W4 /WX)
else()
    target_compile_options(embedded_logger PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

if(LOG_BUILD_TESTS)
    enable_testing()
    add_executable(test_log tests/test_log.c)
    target_link_libraries(test_log PRIVATE embedded_logger)
    if(MSVC)
        target_compile_options(test_log PRIVATE /W4 /WX)
    else()
        target_compile_options(test_log PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
    endif()
    add_test(NAME embedded_logger_unit_tests COMMAND test_log)
endif()
