add_library(rdm_warnings INTERFACE)

if(MSVC)
    target_compile_options(rdm_warnings INTERFACE
        /W4
        /WX
        /utf-8
    )
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(rdm_warnings INTERFACE
        -Wall
        -Wextra
        -Wpedantic
        -Werror
    )
endif()

if(WIN32)
    target_compile_definitions(rdm_warnings INTERFACE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        UNICODE
        _UNICODE
    )
endif()
