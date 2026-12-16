option(ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)

add_library(rdm_sanitizers INTERFACE)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU" AND NOT MSVC)
    if(ENABLE_ASAN)
        add_compile_options(
            -fsanitize=address
            -fno-omit-frame-pointer
            -g
        )
        add_compile_definitions(_DISABLE_STL_ANNOTATION)
        add_link_options(-fsanitize=address)
    endif()

    if(ENABLE_FUZZERS)
        add_compile_options(-fsanitize=fuzzer-no-link)
        add_compile_definitions(_DISABLE_STL_ANNOTATION)
    endif()

    if(ENABLE_UBSAN)
        target_compile_options(rdm_sanitizers INTERFACE
            -fsanitize=undefined
            -fsanitize-trap=undefined
            -fno-omit-frame-pointer
            -g
        )
    endif()
elseif(MSVC)
    if(ENABLE_ASAN)
        target_compile_options(rdm_sanitizers INTERFACE
            /fsanitize=address
            /Zi
            /Oy-
        )
    endif()
endif()
