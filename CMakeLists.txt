cmake_minimum_required(VERSION 3.18)
project(GPUTrace VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(GPUTRACE_ENABLE_EBPF "Enable Linux libbpf CO-RE kernel collector" OFF)
option(GPUTRACE_ENABLE_CUPTI "Enable NVIDIA CUPTI GPU activity collector" OFF)

add_library(gputrace_core STATIC
  src/correlator.cpp
  src/perfetto_exporter.cpp
  src/ebpf_collector.cpp
  src/cupti_collector.cpp
  src/workload_sim.cpp
)

target_include_directories(gputrace_core PUBLIC include ebpf)
target_compile_options(gputrace_core PRIVATE -Wall -Wextra -Wpedantic)

if(GPUTRACE_ENABLE_EBPF)
  target_compile_definitions(gputrace_core PUBLIC GPUTRACE_ENABLE_EBPF)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(LIBBPF REQUIRED libbpf)
  target_include_directories(gputrace_core PRIVATE ${LIBBPF_INCLUDE_DIRS} ${CMAKE_BINARY_DIR})
  target_link_libraries(gputrace_core PUBLIC ${LIBBPF_LIBRARIES} elf z)
endif()

if(GPUTRACE_ENABLE_CUPTI)
  target_compile_definitions(gputrace_core PUBLIC GPUTRACE_ENABLE_CUPTI)
  find_path(CUPTI_INCLUDE_DIR cupti.h HINTS /usr/local/cuda/extras/CUPTI/include /usr/local/cuda/include)
  find_library(CUPTI_LIBRARY cupti HINTS /usr/local/cuda/extras/CUPTI/lib64 /usr/local/cuda/lib64)
  target_include_directories(gputrace_core PRIVATE ${CUPTI_INCLUDE_DIR})
  target_link_libraries(gputrace_core PUBLIC ${CUPTI_LIBRARY})
endif()

add_executable(gputrace src/main.cpp)
target_link_libraries(gputrace PRIVATE gputrace_core)

enable_testing()
add_executable(test_gputrace tests/test_gputrace.cpp)
target_link_libraries(test_gputrace PRIVATE gputrace_core)
add_test(NAME gputrace_unit_tests COMMAND test_gputrace)
