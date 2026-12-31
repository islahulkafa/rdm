add_library(rdm_base STATIC
    base/clock.cpp
    base/crc32.cpp
    base/json.cpp
    base/log.cpp
    base/utf.cpp
    base/version.cpp
)

target_compile_features(rdm_base PUBLIC cxx_std_23)
target_include_directories(rdm_base PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(rdm_base
    PRIVATE
        rdm_warnings
        rdm_sanitizers
)

add_library(rdm_engine_logic STATIC
    engine/file_naming.cpp
    engine/range_set.cpp
    engine/rate_limiter.cpp
    engine/retry_policy.cpp
    engine/segment_table.cpp
    engine/speed_meter.cpp
)

target_compile_features(rdm_engine_logic PUBLIC cxx_std_23)
target_include_directories(rdm_engine_logic PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(rdm_engine_logic
    PUBLIC
        rdm_base
    PRIVATE
        rdm_warnings
        rdm_sanitizers
)

add_library(rdm_os_crypto STATIC
    os/hash_cng.cpp
)

target_compile_features(rdm_os_crypto PUBLIC cxx_std_23)
target_include_directories(rdm_os_crypto PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(rdm_os_crypto
    PUBLIC
        rdm_base
    PRIVATE
        rdm_warnings
        rdm_sanitizers
        $<$<BOOL:${WIN32}>:bcrypt>
)

add_library(rdm_os STATIC
    os/crash_handler.cpp
    os/dns.cpp
    os/dpapi.cpp
    os/file_io.cpp
    os/iocp.cpp
    os/paths.cpp
    os/pipe.cpp
    os/socket.cpp
    os/system_proxy.cpp
    os/tls_schannel.cpp
)

target_compile_features(rdm_os PUBLIC cxx_std_23)
target_include_directories(rdm_os PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(rdm_os
    PUBLIC
        rdm_base
        rdm_engine_logic
        rdm_os_crypto
    PRIVATE
        rdm_warnings
        rdm_sanitizers
        $<$<BOOL:${WIN32}>:advapi32>
        $<$<BOOL:${WIN32}>:ws2_32>
        $<$<BOOL:${WIN32}>:mswsock>
        $<$<BOOL:${WIN32}>:secur32>
        $<$<BOOL:${WIN32}>:crypt32>
        $<$<BOOL:${WIN32}>:winhttp>
        $<$<BOOL:${WIN32}>:shell32>
        $<$<BOOL:${WIN32}>:ole32>
)

add_library(rdm_core STATIC
    http/connection.cpp
    http/connection_pool.cpp
    http/proxy.cpp
    engine/batch_parser.cpp
    engine/buffer_pool.cpp
    engine/disk_writer.cpp
    engine/checksum.cpp
    engine/download_task.cpp
    engine/engine.cpp
    engine/library_store.cpp
    engine/queue.cpp
    engine/resume_file.cpp
    engine/scheduler.cpp
    engine/settings.cpp
)

target_compile_features(rdm_core PUBLIC cxx_std_23)
target_include_directories(rdm_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(rdm_core
    PUBLIC
        rdm_base
        rdm_engine_logic
        rdm_http_proto
        rdm_os
    PRIVATE
        rdm_warnings
        rdm_sanitizers
)

add_library(rdm_native_host STATIC
    host/native_messaging.cpp
)

target_compile_features(rdm_native_host PUBLIC cxx_std_23)
target_include_directories(rdm_native_host PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(rdm_native_host
    PUBLIC
        rdm_base
        rdm_os
    PRIVATE
        rdm_warnings
        rdm_sanitizers
)

add_executable(rdm_host
    host/main.cpp
)

target_compile_features(rdm_host PRIVATE cxx_std_23)
target_link_libraries(rdm_host
    PRIVATE
        rdm_native_host
        rdm_warnings
        rdm_sanitizers
)

add_executable(rdm_cli
    cli/main.cpp
)

target_compile_features(rdm_cli PRIVATE cxx_std_23)
target_link_libraries(rdm_cli
    PRIVATE
        rdm_core
        rdm_warnings
        rdm_sanitizers
)

add_library(rdm_ui_layout STATIC
    ui/layout/theme.cpp
    ui/layout/ui_state.cpp
    ui/layout/widget_state.cpp
    ui/layout/yoga_node.cpp
)

target_compile_features(rdm_ui_layout PUBLIC cxx_std_23)
target_include_directories(rdm_ui_layout PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(rdm_ui_layout
    PUBLIC
        yogacore
    PRIVATE
        rdm_core
        rdm_warnings
        rdm_sanitizers
)

add_library(rdm_http_proto STATIC
    http/auth.cpp
    http/chunked.cpp
    http/content_disposition.cpp
    http/cookie_jar.cpp
    http/request.cpp
    http/response_parser.cpp
    http/url.cpp
)

target_compile_features(rdm_http_proto PUBLIC cxx_std_23)
target_include_directories(rdm_http_proto PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(rdm_http_proto
    PUBLIC
        rdm_base
        rdm_engine_logic
        rdm_os_crypto
    PRIVATE
        rdm_warnings
        rdm_sanitizers
        $<$<BOOL:${WIN32}>:normaliz>
)

if(WIN32 AND RDM_HAS_SKIA)
    add_library(rdm_ui_platform STATIC
        ui/platform/gpu_context.cpp
        ui/platform/window_surface.cpp
        ui/platform/win32_window.cpp
        ui/platform/windows_integration.cpp
    )

    target_compile_features(rdm_ui_platform PUBLIC cxx_std_23)
    target_compile_definitions(rdm_ui_platform PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_include_directories(rdm_ui_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(rdm_ui_platform
        PUBLIC
            rdm_base
            rdm_ui_layout
            rdm_skia
        PRIVATE
            rdm_warnings
            rdm_sanitizers
            dwmapi
            dxguid
            shell32
    )

    add_library(rdm_ui_widgets STATIC
        ui/widgets/icons.cpp
        ui/widgets/segment_map.cpp
        ui/widgets/speed_chart.cpp
        ui/widgets/widgets.cpp
    )

    target_compile_features(rdm_ui_widgets PUBLIC cxx_std_23)
    target_compile_definitions(rdm_ui_widgets PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_include_directories(rdm_ui_widgets PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(rdm_ui_widgets
        PUBLIC
            rdm_core
            rdm_ui_layout
            rdm_skia
        PRIVATE
            rdm_warnings
            rdm_sanitizers
    )

    add_executable(rdm WIN32
        ui/main.cpp
        ui/windows/about_dialog.cpp
        ui/windows/add_url_dialog.cpp
        ui/windows/app.cpp
        ui/windows/batch_dialog.cpp
        ui/windows/category_dialog.cpp
        ui/windows/checksum_dialog.cpp
        ui/windows/download_complete_dialog.cpp
        ui/windows/main_window.cpp
        ui/windows/progress_window.cpp
        ui/windows/properties_dialog.cpp
        ui/windows/remove_dialog.cpp
        ui/windows/scheduler_dialog.cpp
        ui/windows/settings_dialog.cpp
        ui/windows/skia_window_host.cpp
        ui/platform/rdm.rc
    )

    set_source_files_properties(ui/platform/rdm.rc PROPERTIES
        OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/assets/rdm.ico"
    )

    target_compile_features(rdm PRIVATE cxx_std_23)
    target_compile_definitions(rdm PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(rdm
        PRIVATE
            rdm_core
            rdm_native_host
            rdm_ui_layout
            rdm_ui_platform
            rdm_ui_widgets
            rdm_warnings
            rdm_sanitizers
            shell32
    )
endif()
