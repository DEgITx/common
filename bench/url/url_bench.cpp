// degitx::url costs.
//
//   parse_short / parse_long   Url::parse of a typical link and of a 200-byte URL with a query
//                              (per URL; includes copying the text into the Url);
//   resolve                    a relative link against a page URL, as when absolutizing the
//                              links of a feed item;
//   normalize                  normalized() of a URL that needs every rule;
//   percent_encode / _decode   1 KiB of text with one byte in eight to escape (bytes/s);
//   sanitize                   a 100-byte URL from the wild with spaces and non-ASCII;
//   query_params               iterating eight parameters.

#include <degitx/url/url.hpp>

#include <benchmark/benchmark.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace degitx::url {
namespace {

constexpr std::string_view kShort = "https://example.com/news/2026/12/item.html";
constexpr std::string_view kLong =
    "https://user@static.example-cdn.com:8443/assets/images/2026/12/13/thumbnails/"
    "large/photo-of-the-day.jpg?width=1280&height=720&quality=85&format=webp&cache=1"
    "&utm_source=rss&utm_medium=feed#section-2";

void BM_parse_short(benchmark::State& state) {
    for (auto _ : state) {
        Result<Url> url = Url::parse(kShort);
        benchmark::DoNotOptimize(url);
    }
}
BENCHMARK(BM_parse_short);

void BM_parse_long(benchmark::State& state) {
    for (auto _ : state) {
        Result<Url> url = Url::parse(kLong);
        benchmark::DoNotOptimize(url);
    }
}
BENCHMARK(BM_parse_long);

void BM_resolve(benchmark::State& state) {
    const Url base = Url::parse("https://example.com/blog/2026/12/post.html?page=2").value();
    for (auto _ : state) {
        Result<Url> url = base.resolve("../../2025/01/older-post.html#comments");
        benchmark::DoNotOptimize(url);
    }
}
BENCHMARK(BM_resolve);

void BM_normalize(benchmark::State& state) {
    const Url url = Url::parse("HTTPS://Example.COM:443/a/./b/../%7Ec/%2f?q=%3d%41#F").value();
    for (auto _ : state) {
        Url normal = url.normalized();
        benchmark::DoNotOptimize(normal);
    }
}
BENCHMARK(BM_normalize);

std::string make_text(std::size_t size) {
    std::string text;
    for (std::size_t i = 0; i < size; ++i) {
        text += i % 8 == 7 ? ' ' : static_cast<char>('a' + (i % 26));
    }
    return text;
}

void BM_percent_encode(benchmark::State& state) {
    const std::string text = make_text(1024);
    std::string out;
    for (auto _ : state) {
        out.clear();
        percent_encode_to(out, text, EncodeSet::path_segment);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(text.size()));
}
BENCHMARK(BM_percent_encode);

void BM_percent_decode(benchmark::State& state) {
    const std::string text = percent_encode(make_text(1024), EncodeSet::path_segment);
    std::string out;
    for (auto _ : state) {
        out.clear();
        Status status = percent_decode_to(out, text);
        benchmark::DoNotOptimize(status);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(text.size()));
}
BENCHMARK(BM_percent_decode);

void BM_sanitize(benchmark::State& state) {
    const std::string_view text = " https://example.com/новости/item 42.html?tag=c++ & co|x#top ";
    for (auto _ : state) {
        std::string repaired = sanitize(text);
        benchmark::DoNotOptimize(repaired);
    }
}
BENCHMARK(BM_sanitize);

void BM_query_params(benchmark::State& state) {
    const std::string_view query = "a=1&bb=22&ccc=333&d=4&e=five&f=&g=7&hhhh=8";
    for (auto _ : state) {
        std::size_t total = 0;
        for (const QueryParam& param : query_params(query)) {
            total += param.name.size() + param.value.size();
        }
        benchmark::DoNotOptimize(total);
    }
}
BENCHMARK(BM_query_params);

} // namespace
} // namespace degitx::url
