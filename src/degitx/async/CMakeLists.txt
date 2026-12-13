degitx_add_component(async
    SOURCES
        async.hpp
        clock.cpp
        clock.hpp
        detail/poll_event.hpp
        detail/timer_heap.hpp
        event_loop.cpp
        event_loop.hpp
        platform/poller.hpp
        socket_handle.hpp
        thread_pool.cpp
        thread_pool.hpp
    WINDOWS_SOURCES
        platform/poller_windows.cpp
    POSIX_SOURCES
        platform/poller_posix.cpp
    LINUX_SOURCES
        platform/poller_linux.cpp
    APPLE_SOURCES
        platform/poller_apple.cpp
    PUBLIC_DEPS
        degitx::core
        degitx::sys
)
if(DEGITX_SYSTEM STREQUAL "windows")
    target_link_libraries(degitx_async PRIVATE ws2_32)
endif()
