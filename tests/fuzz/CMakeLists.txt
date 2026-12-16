set(RDM_FUZZ_TARGETS
    fuzz_response_parser
    fuzz_chunked
    fuzz_url
    fuzz_json
    fuzz_content_disposition
)

foreach(_target ${RDM_FUZZ_TARGETS})
    add_executable(${_target} ${_target}.cpp)
    target_include_directories(${_target} PRIVATE "${CMAKE_SOURCE_DIR}/src")
    target_link_libraries(${_target}
        PRIVATE
            rdm_http_proto
            rdm_warnings
    )
    target_compile_options(${_target} PRIVATE -fsanitize=fuzzer,address -fno-omit-frame-pointer -g)
    target_link_options(${_target} PRIVATE -fsanitize=fuzzer,address)
endforeach()
