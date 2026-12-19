degitx_add_test(async
    SOURCES
        channel_test.cpp
        event_loop_test.cpp
        io_test.cpp
        loop_fixture.hpp
        loop_thread_test.cpp
        offload_test.cpp
        readiness_test.cpp
        sockets.cpp
        sockets.hpp
        stop_test.cpp
        sync_test.cpp
        task_helpers.hpp
        task_scope_test.cpp
        task_test.cpp
        thread_pool_test.cpp
        timeout_test.cpp
        timer_heap_test.cpp
        when_test.cpp
)
if(DEGITX_SYSTEM STREQUAL "windows")
    target_link_libraries(degitx_test_async PRIVATE ws2_32)
endif()
