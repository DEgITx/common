#include <degitx/core/arena.hpp>
#include <degitx/core/random.hpp>
#include <degitx/json/json.hpp>

#include <benchmark/benchmark.h>

#ifdef DEGITX_BENCH_HAVE_NLOHMANN
#include <nlohmann/json.hpp>
#endif
#ifdef DEGITX_BENCH_HAVE_RAPIDJSON
#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace json = degitx::json;

// --- Documents (generated deterministically) ----------------------------------------------------

std::string random_words(degitx::Xoshiro256PlusPlus& rng, int words) {
    static constexpr std::array<std::string_view, 12> kWords = {
        "release", "parser", "network", "fast",  "update", "memory",
        "thread",  "server", "client",  "async", "cache",  "vector"};
    std::string text;
    for (int i = 0; i < words; ++i) {
        if (i != 0) {
            text.push_back(' ');
        }
        text.append(kWords[static_cast<std::size_t>(degitx::uniform_below(rng, kWords.size()))]);
    }
    return text;
}

// An API payload: 500 feed items with strings, integers, doubles, booleans and nesting.
std::string api_document() {
    degitx::Xoshiro256PlusPlus rng(1);
    json::Value items = json::array();
    for (int i = 0; i < 500; ++i) {
        items.push_back(json::object({
            {"id", 1'000'000 + i},
            {"title", random_words(rng, 8)},
            {"url", std::format("https://example.com/items/{}/{}", i, random_words(rng, 1))},
            {"score", degitx::uniform_double(rng) * 1000},
            {"comments", degitx::uniform_int(rng, 0, 5000)},
            {"tags", json::array({random_words(rng, 1), random_words(rng, 1)})},
            {"author", json::object({{"name", random_words(rng, 1)},
                                     {"karma", degitx::uniform_int(rng, 0, 100000)}})},
            {"dead", degitx::bernoulli(rng, 0.1)},
        }));
    }
    return json::write(json::object({{"items", std::move(items)}, {"count", 500}}));
}

// Coordinates: 20k doubles (number parsing dominates).
std::string numbers_document() {
    degitx::Xoshiro256PlusPlus rng(2);
    json::Value points = json::array();
    for (int i = 0; i < 10000; ++i) {
        points.push_back(json::array(
            {degitx::uniform_double(rng) * 360 - 180, degitx::uniform_double(rng) * 180 - 90}));
    }
    return json::write(points);
}

// Text: 2000 strings with escapes and non-ASCII (string decoding dominates).
std::string strings_document() {
    degitx::Xoshiro256PlusPlus rng(3);
    json::Value texts = json::array();
    for (int i = 0; i < 2000; ++i) {
        std::string text = random_words(rng, 10);
        text +=
            i % 3 == 0 ? "\n\"quoted\"\t" : " \xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 ";
        text += random_words(rng, 5);
        texts.push_back(std::move(text));
    }
    return json::write(texts);
}

const std::string& document(std::int64_t which) {
    static const std::string kApi = api_document();
    static const std::string kNumbers = numbers_document();
    static const std::string kStrings = strings_document();
    switch (which) {
    case 0:
        return kApi;
    case 1:
        return kNumbers;
    default:
        return kStrings;
    }
}

void name_document(benchmark::State& state) {
    static constexpr std::array<const char*, 3> kNames = {"api", "numbers", "strings"};
    state.SetLabel(kNames[static_cast<std::size_t>(state.range(0))]);
}

void set_bytes(benchmark::State& state, std::size_t size) {
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(size));
}

// --- Parsing
// ----------------------------------------------------------------------------------------

struct NullHandler {
    bool on_null() { return true; }
    bool on_bool(bool /*value*/) { return true; }
    bool on_int64(std::int64_t value) { return sink(static_cast<std::uint64_t>(value)); }
    bool on_uint64(std::uint64_t value) { return sink(value); }
    bool on_double(double value) { return sink(static_cast<std::uint64_t>(value)); }
    bool on_string(std::string_view value) { return sink(value.size()); }
    bool on_key(std::string_view key) { return sink(key.size()); }
    bool on_begin_object() { return true; }
    bool on_end_object() { return true; }
    bool on_begin_array() { return true; }
    bool on_end_array() { return true; }
    bool sink(std::uint64_t value) {
        total += value;
        return true;
    }
    std::uint64_t total = 0;
};

void bm_parse_sax(benchmark::State& state) {
    const std::string& text = document(state.range(0));
    for (auto _ : state) {
        NullHandler handler;
        degitx::Status status = json::parse_sax(text, handler);
        benchmark::DoNotOptimize(status);
        benchmark::DoNotOptimize(handler.total);
    }
    set_bytes(state, text.size());
    name_document(state);
}
BENCHMARK(bm_parse_sax)->DenseRange(0, 2);

void bm_parse_dom(benchmark::State& state) {
    const std::string& text = document(state.range(0));
    for (auto _ : state) {
        degitx::Result<json::Value> doc = json::parse(text);
        benchmark::DoNotOptimize(doc);
    }
    set_bytes(state, text.size());
    name_document(state);
}
BENCHMARK(bm_parse_dom)->DenseRange(0, 2);

void bm_parse_dom_arena(benchmark::State& state) {
    const std::string& text = document(state.range(0));
    degitx::MonotonicArena arena(1 << 20);
    for (auto _ : state) {
        {
            degitx::Result<json::Value> doc = json::parse(text, {}, &arena);
            benchmark::DoNotOptimize(doc);
        }
        arena.reset();
    }
    set_bytes(state, text.size());
    name_document(state);
}
BENCHMARK(bm_parse_dom_arena)->DenseRange(0, 2);

#ifdef DEGITX_BENCH_HAVE_NLOHMANN
void bm_parse_nlohmann(benchmark::State& state) {
    const std::string& text = document(state.range(0));
    for (auto _ : state) {
        nlohmann::json doc = nlohmann::json::parse(text, nullptr, false);
        benchmark::DoNotOptimize(doc);
    }
    set_bytes(state, text.size());
    name_document(state);
}
BENCHMARK(bm_parse_nlohmann)->DenseRange(0, 2);
#endif

#ifdef DEGITX_BENCH_HAVE_RAPIDJSON
void bm_parse_rapidjson(benchmark::State& state) {
    const std::string& text = document(state.range(0));
    for (auto _ : state) {
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseFullPrecisionFlag>(text.data(), text.size());
        benchmark::DoNotOptimize(doc.HasParseError());
    }
    set_bytes(state, text.size());
    name_document(state);
}
BENCHMARK(bm_parse_rapidjson)->DenseRange(0, 2);
#endif

// --- Writing
// ----------------------------------------------------------------------------------------

void bm_write(benchmark::State& state) {
    const std::string& text = document(state.range(0));
    const json::Value doc = *json::parse(text);
    std::string out;
    for (auto _ : state) {
        out.clear();
        json::write(out, doc);
        benchmark::DoNotOptimize(out.data());
    }
    set_bytes(state, out.size());
    name_document(state);
}
BENCHMARK(bm_write)->DenseRange(0, 2);

void bm_write_pretty(benchmark::State& state) {
    const json::Value doc = *json::parse(document(0));
    std::string out;
    for (auto _ : state) {
        out.clear();
        json::write(out, doc, {.indent = 2});
        benchmark::DoNotOptimize(out.data());
    }
    set_bytes(state, out.size());
}
BENCHMARK(bm_write_pretty);

#ifdef DEGITX_BENCH_HAVE_NLOHMANN
void bm_write_nlohmann(benchmark::State& state) {
    const nlohmann::json doc = nlohmann::json::parse(document(state.range(0)));
    std::string out;
    for (auto _ : state) {
        out = doc.dump();
        benchmark::DoNotOptimize(out.data());
    }
    set_bytes(state, out.size());
    name_document(state);
}
BENCHMARK(bm_write_nlohmann)->DenseRange(0, 2);
#endif

#ifdef DEGITX_BENCH_HAVE_RAPIDJSON
void bm_write_rapidjson(benchmark::State& state) {
    const std::string& text = document(state.range(0));
    rapidjson::Document doc;
    doc.Parse<rapidjson::kParseFullPrecisionFlag>(text.data(), text.size());
    std::size_t size = 0;
    for (auto _ : state) {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        doc.Accept(writer);
        size = buffer.GetSize();
        benchmark::DoNotOptimize(buffer.GetString());
    }
    set_bytes(state, size);
    name_document(state);
}
BENCHMARK(bm_write_rapidjson)->DenseRange(0, 2);
#endif

// --- Struct binding
// ----------------------------------------------------------------------------------------

// The api document as structs.
struct BenchAuthor {
    std::string name;
    std::int64_t karma = 0;
};
DEGITX_JSON_FIELDS(BenchAuthor, name, karma);

struct BenchItem {
    std::int64_t id = 0;
    std::string title;
    std::string url;
    double score = 0;
    std::int64_t comments = 0;
    std::vector<std::string> tags;
    BenchAuthor author;
    bool dead = false;
};
DEGITX_JSON_FIELDS(BenchItem, id, title, url, score, comments, tags, author, dead);

struct BenchFeed {
    std::vector<BenchItem> items;
    std::int64_t count = 0;
};
DEGITX_JSON_FIELDS(BenchFeed, items, count);

#ifdef DEGITX_BENCH_HAVE_NLOHMANN
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(BenchAuthor, name, karma)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(BenchItem, id, title, url, score, comments, tags, author, dead)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(BenchFeed, items, count)
#endif

void bm_bind_parse(benchmark::State& state) {
    const std::string& text = document(0);
    for (auto _ : state) {
        degitx::Result<BenchFeed> feed = json::parse<BenchFeed>(text);
        benchmark::DoNotOptimize(feed);
    }
    set_bytes(state, text.size());
}
BENCHMARK(bm_bind_parse);

void bm_bind_write(benchmark::State& state) {
    const BenchFeed feed = json::parse<BenchFeed>(document(0)).value();
    std::string out;
    for (auto _ : state) {
        out.clear();
        json::write(out, feed);
        benchmark::DoNotOptimize(out.data());
    }
    set_bytes(state, out.size());
}
BENCHMARK(bm_bind_write);

#ifdef DEGITX_BENCH_HAVE_NLOHMANN
void bm_bind_parse_nlohmann(benchmark::State& state) {
    const std::string& text = document(0);
    for (auto _ : state) {
        auto feed = nlohmann::json::parse(text).get<BenchFeed>();
        benchmark::DoNotOptimize(feed);
    }
    set_bytes(state, text.size());
}
BENCHMARK(bm_bind_parse_nlohmann);

void bm_bind_write_nlohmann(benchmark::State& state) {
    const BenchFeed feed = json::parse<BenchFeed>(document(0)).value();
    std::string out;
    for (auto _ : state) {
        out = nlohmann::json(feed).dump();
        benchmark::DoNotOptimize(out.data());
    }
    set_bytes(state, out.size());
}
BENCHMARK(bm_bind_write_nlohmann);
#endif

// --- Lookup
// ------------------------------------------------------------------------------------------

void bm_object_find(benchmark::State& state) {
    json::Object object;
    const auto members = static_cast<int>(state.range(0));
    for (int i = 0; i < members; ++i) {
        object.insert(std::format("field_{}", i), i);
    }
    const std::string key = std::format("field_{}", members - 1); // the worst case for a scan
    for (auto _ : state) {
        std::string_view view = key;
        benchmark::DoNotOptimize(view);
        benchmark::DoNotOptimize(object.find(view));
    }
}
BENCHMARK(bm_object_find)->Arg(4)->Arg(16)->Arg(17)->Arg(64)->Arg(1024);

} // namespace
