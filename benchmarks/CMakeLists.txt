add_executable(assistlexflow_bench
    src/bench_main.cpp
    src/bench_micro.cpp
    src/bench_scenarios.cpp
)
target_compile_features(assistlexflow_bench PRIVATE cxx_std_20)
set_target_properties(assistlexflow_bench PROPERTIES
    CXX_EXTENSIONS OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)
target_include_directories(assistlexflow_bench PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(assistlexflow_bench PRIVATE
    assistlexflow
    vendor::cpp-httplib
    vendor::nlohmann
)
if(MSVC)
    target_compile_options(assistlexflow_bench PRIVATE /W4 /utf-8)
else()
    target_compile_options(assistlexflow_bench PRIVATE -Wall -Wextra -Wpedantic)
endif()
