degitx_add_test(json
    SOURCES
        bind_macro_test.cpp
        bind_test.cpp
        patch_test.cpp
        pointer_test.cpp
        reader_test.cpp
        value_test.cpp
        writer_test.cpp
)

# Consumers may build with the traditional MSVC preprocessor; the binding macros must work there.
if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set_source_files_properties(bind_macro_test.cpp PROPERTIES COMPILE_OPTIONS "/Zc:preprocessor-")
endif()
