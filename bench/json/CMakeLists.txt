degitx_add_bench(json
    SOURCES json_bench.cpp
)

# Head-to-head baselines, when the vcpkg feature "bench-baselines" is installed:
#   cmake --preset windows-msvc-release -B build/bench-baselines \
#         -DVCPKG_MANIFEST_FEATURES=bench-baselines
find_package(nlohmann_json CONFIG QUIET)
find_package(RapidJSON CONFIG QUIET)
if(nlohmann_json_FOUND)
    target_link_libraries(degitx_bench_json PRIVATE nlohmann_json::nlohmann_json)
    target_compile_definitions(degitx_bench_json PRIVATE DEGITX_BENCH_HAVE_NLOHMANN=1)
endif()
if(RapidJSON_FOUND)
    target_link_libraries(degitx_bench_json PRIVATE rapidjson)
    target_compile_definitions(degitx_bench_json PRIVATE DEGITX_BENCH_HAVE_RAPIDJSON=1)
endif()
