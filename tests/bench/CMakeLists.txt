add_executable(rdm_bench
    bench_rdm.cpp
    ../support/test_server.cpp
)

target_link_libraries(rdm_bench
    PRIVATE
        rdm_core
        rdm_warnings
        rdm_sanitizers
        benchmark::benchmark
        $<$<BOOL:${WIN32}>:ws2_32>
        $<$<BOOL:${WIN32}>:secur32>
        $<$<BOOL:${WIN32}>:crypt32>
        $<$<BOOL:${WIN32}>:ncrypt>
)

target_include_directories(rdm_bench
    PRIVATE
        "${CMAKE_SOURCE_DIR}/src"
        "${CMAKE_SOURCE_DIR}/tests"
)
