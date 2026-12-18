#include <degitx/bencode/bencode.hpp>
#include <degitx/core/random.hpp>

#include <benchmark/benchmark.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace bencode = degitx::bencode;

// --- Documents (generated deterministically) ----------------------------------------------------

std::string random_bytes(degitx::Xoshiro256PlusPlus& rng, std::size_t size) {
    std::string bytes(size, '\0');
    for (char& c : bytes) {
        c = static_cast<char>(rng() & 0xFFU);
    }
    return bytes;
}

// A DHT get_peers query (BEP 5): ~100 bytes.
std::string krpc_query() {
    degitx::Xoshiro256PlusPlus rng(1);
    std::string out;
    bencode::Writer w(out);
    w.begin_dict();
    w.key("a");
    w.begin_dict();
    w.key("id");
    w.value(random_bytes(rng, 20));
    w.key("info_hash");
    w.value(random_bytes(rng, 20));
    w.end_dict();
    w.key("q");
    w.value("get_peers");
    w.key("t");
    w.value(random_bytes(rng, 2));
    w.key("y");
    w.value("q");
    w.end_dict();
    return out;
}

// A get_peers response with 8 nodes, 8 peers and a token: ~380 bytes.
std::string krpc_response() {
    degitx::Xoshiro256PlusPlus rng(2);
    std::string out;
    bencode::Writer w(out);
    w.begin_dict();
    w.key("ip");
    w.value(random_bytes(rng, 6));
    w.key("r");
    w.begin_dict();
    w.key("id");
    w.value(random_bytes(rng, 20));
    w.key("nodes");
    w.value(random_bytes(rng, std::size_t{8} * 26));
    w.key("token");
    w.value(random_bytes(rng, 8));
    w.key("values");
    w.begin_list();
    for (int i = 0; i < 8; ++i) {
        w.value(random_bytes(rng, 6));
    }
    w.end_list();
    w.end_dict();
    w.key("t");
    w.value(random_bytes(rng, 2));
    w.key("y");
    w.value("r");
    w.end_dict();
    return out;
}

// A multi-file torrent: 1000 files in nested directories, 2000 pieces.
std::string metainfo() {
    degitx::Xoshiro256PlusPlus rng(3);
    std::string out;
    bencode::Writer w(out);
    w.begin_dict();
    w.key("announce");
    w.value("udp://tracker.example.org:6969/announce");
    w.key("creation date");
    w.value(1'700'000'000);
    w.key("info");
    w.begin_dict();
    w.key("files");
    w.begin_list();
    for (int i = 0; i < 1000; ++i) {
        w.begin_dict();
        w.key("length");
        w.value(degitx::uniform_int(rng, 1, 1 << 30));
        w.key("path");
        w.begin_list();
        w.value(std::format("dir{}", i / 100));
        w.value(std::format("file number {}.bin", i));
        w.end_list();
        w.end_dict();
    }
    w.end_list();
    w.key("name");
    w.value("collection");
    w.key("piece length");
    w.value(1 << 20);
    w.key("pieces");
    w.value(random_bytes(rng, std::size_t{2000} * 20));
    w.end_dict();
    w.end_dict();
    return out;
}

const std::string& document(std::int64_t index) {
    static const std::string kQuery = krpc_query();
    static const std::string kResponse = krpc_response();
    static const std::string kMetainfo = metainfo();
    switch (index) {
    case 0:
        return kQuery;
    case 1:
        return kResponse;
    default:
        return kMetainfo;
    }
}

void name_document(benchmark::State& state) {
    static constexpr std::array<const char*, 3> kNames = {"query", "response", "metainfo"};
    state.SetLabel(kNames[static_cast<std::size_t>(state.range(0))]);
}

void set_bytes(benchmark::State& state, std::size_t size) {
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(size));
}

// What a consumer reads from each document.
std::size_t read_fields(const bencode::Node& root) {
    std::size_t total = root.find("t").get_string().value_or("").size();
    total += root.find("y").get_string().value_or("").size();
    const bencode::Node args = root.find("a");
    total += args.find("id").get_string().value_or("").size();
    total += args.find("info_hash").get_string().value_or("").size();
    const bencode::Node reply = root.find("r");
    total += reply.find("nodes").get_string().value_or("").size();
    total += reply.find("token").get_string().value_or("").size();
    for (const bencode::Node peer : reply.find("values").elements()) {
        total += peer.get_string().value_or("").size();
    }
    const bencode::Node info = root.find("info");
    total += info.raw().size();
    for (const bencode::Node file : info.find("files").elements()) {
        total += static_cast<std::size_t>(file.find("length").get_integer().value_or(0));
        for (const bencode::Node part : file.find("path").elements()) {
            total += part.get_string().value_or("").size();
        }
    }
    return total;
}

// --- Decoding ----------------------------------------------------------------------------------

// Into one Document, as a DHT node decodes datagram after datagram.
void bm_decode(benchmark::State& state) {
    const std::string& text = document(state.range(0));
    bencode::Document doc;
    for (auto _ : state) {
        degitx::Status status = bencode::decode(text, doc);
        benchmark::DoNotOptimize(status);
        benchmark::DoNotOptimize(doc.root());
    }
    set_bytes(state, text.size());
    name_document(state);
}
BENCHMARK(bm_decode)->DenseRange(0, 2);

// A new Document each time: the index is allocated.
void bm_decode_new(benchmark::State& state) {
    const std::string& text = document(state.range(0));
    for (auto _ : state) {
        degitx::Result<bencode::Document> doc = bencode::decode(text);
        benchmark::DoNotOptimize(doc);
    }
    set_bytes(state, text.size());
    name_document(state);
}
BENCHMARK(bm_decode_new)->DenseRange(0, 2);

void bm_decode_and_read(benchmark::State& state) {
    const std::string& text = document(state.range(0));
    bencode::Document doc;
    for (auto _ : state) {
        degitx::Status status = bencode::decode(text, doc);
        benchmark::DoNotOptimize(status);
        benchmark::DoNotOptimize(read_fields(doc.root()));
    }
    set_bytes(state, text.size());
    name_document(state);
}
BENCHMARK(bm_decode_and_read)->DenseRange(0, 2);

// --- Encoding ----------------------------------------------------------------------------------

// Re-encodes a decoded document field by field (lists and dictionaries recursively).
void write_node(bencode::Writer<std::vector<std::uint8_t>>& w, const bencode::Node& node) {
    switch (node.type()) {
    case bencode::Type::integer:
        w.value(node.as_integer());
        break;
    case bencode::Type::string:
        w.value(node.as_string());
        break;
    case bencode::Type::list:
        w.begin_list();
        for (const bencode::Node element : node.elements()) {
            write_node(w, element);
        }
        w.end_list();
        break;
    case bencode::Type::dict:
        w.begin_dict();
        for (const auto& [key, value] : node.items()) {
            w.key(key);
            write_node(w, value);
        }
        w.end_dict();
        break;
    }
}

void bm_encode(benchmark::State& state) {
    const std::string& text = document(state.range(0));
    const degitx::Result<bencode::Document> doc = bencode::decode(text);
    std::vector<std::uint8_t> out;
    for (auto _ : state) {
        out.clear();
        bencode::Writer w(out);
        write_node(w, doc->root());
        benchmark::DoNotOptimize(out.data());
    }
    set_bytes(state, text.size());
    name_document(state);
}
BENCHMARK(bm_encode)->DenseRange(0, 2);

// A KRPC reply built from its fields into a fresh packet, as a DHT node sends it.
void bm_encode_reply(benchmark::State& state) {
    degitx::Xoshiro256PlusPlus rng(4);
    const std::string id = random_bytes(rng, 20);
    const std::string nodes = random_bytes(rng, std::size_t{8} * 26);
    const std::string token = random_bytes(rng, 8);
    for (auto _ : state) {
        std::vector<std::uint8_t> packet;
        packet.reserve(512);
        bencode::Writer w(packet);
        w.begin_dict();
        w.key("r");
        w.begin_dict();
        w.key("id");
        w.value(id);
        w.key("nodes");
        w.value(nodes);
        w.key("token");
        w.value(token);
        w.end_dict();
        w.key("t");
        w.value("aa");
        w.key("y");
        w.value("r");
        w.end_dict();
        benchmark::DoNotOptimize(packet.data());
    }
}
BENCHMARK(bm_encode_reply);

} // namespace
