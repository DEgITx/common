degitx_add_test(async
    SOURCES
        event_loop_test.cpp
        io_test.cpp
        loop_fixture.hpp
        sockets.cpp
        sockets.hpp
        thread_pool_test.cpp
        timer_heap_test.cpp
)
if(DEGITX_SYSTEM STREQUAL "windows")
    target_link_libraries(degitx_test_async PRIVATE ws2_32)
endif()
