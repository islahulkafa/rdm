if(BUILD_TESTING)
    include(GoogleTest)

    set(UNIT_TEST_SOURCES
        unit/test_smoke.cpp
        unit/test_base.cpp
        unit/test_json.cpp
        unit/test_range_set.cpp
        unit/test_segment_table.cpp
        unit/test_rate_limiter.cpp
        unit/test_retry_policy.cpp
        unit/test_file_naming.cpp
        unit/test_url.cpp
        unit/test_response_parser.cpp
        unit/test_chunked.cpp
        unit/test_content_disposition.cpp
        unit/test_auth.cpp
        unit/test_test_server.cpp
        unit/test_os_io.cpp
        unit/test_tls_schannel.cpp
        unit/test_engine_management.cpp
        unit/test_ui_layout.cpp
        unit/test_category_rules.cpp
        unit/test_checksum.cpp
        unit/test_ipc.cpp
        unit/test_native_messaging.cpp
        unit/test_persistence.cpp
        unit/test_log_redaction.cpp
        unit/test_crash_handler.cpp
        unit/test_batch_parser.cpp
        unit/test_scheduler.cpp
        unit/test_cookie_jar.cpp
        unit/test_proxy.cpp
        support/test_server.cpp
    )

    add_executable(unit_tests ${UNIT_TEST_SOURCES})
    target_link_libraries(unit_tests
        PRIVATE
            rdm_core
            rdm_native_host
            rdm_ui_layout
            yogacore
            rdm_warnings
            rdm_sanitizers
            GTest::gtest
            GTest::gmock
            GTest::gtest_main
            $<$<BOOL:${WIN32}>:ws2_32>
            $<$<BOOL:${WIN32}>:secur32>
            $<$<BOOL:${WIN32}>:crypt32>
            $<$<BOOL:${WIN32}>:ncrypt>
    )
    target_include_directories(unit_tests PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/tests")

    gtest_discover_tests(unit_tests
        PROPERTIES
            LABELS "unit"
            DISCOVERY_TIMEOUT 15
    )

    set(INTEGRATION_TEST_SOURCES
        integration/test_single_stream.cpp
        integration/test_segmented_and_resume.cpp
        integration/test_policies.cpp
        integration/test_cli_get.cpp
        support/test_server.cpp
    )
    if(WIN32 AND RDM_HAS_SKIA)
        list(APPEND INTEGRATION_TEST_SOURCES integration/test_ui_selftest.cpp)
    endif()

    add_executable(integration_tests ${INTEGRATION_TEST_SOURCES})
    target_link_libraries(integration_tests
        PRIVATE
            rdm_core
            rdm_warnings
            rdm_sanitizers
            GTest::gtest
            GTest::gmock
            GTest::gtest_main
            $<$<BOOL:${WIN32}>:ws2_32>
            $<$<BOOL:${WIN32}>:secur32>
            $<$<BOOL:${WIN32}>:crypt32>
            $<$<BOOL:${WIN32}>:ncrypt>
    )
    target_include_directories(integration_tests PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/tests")

    gtest_discover_tests(integration_tests
        PROPERTIES
            LABELS "integration"
            DISCOVERY_TIMEOUT 30
    )
endif()

if(ENABLE_FUZZERS)
    add_subdirectory(fuzz)
endif()

if(ENABLE_BENCHMARKS)
    add_subdirectory(bench)
endif()
