#pragma once

// Shared by the HTTP fuzz targets: feeds input to a parser in pieces and records everything it
// reports as one string, so that runs with different splits can be compared byte for byte.

#include <degitx/core/assert.hpp>
#include <degitx/http/parser.hpp>

#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <type_traits>

namespace degitx::http::fuzz {

// Small enough for fuzz inputs (4 KiB by default) to reach every limit.
inline constexpr ParserLimits kLimits{
    .max_head_size = 1024, .max_header_count = 16, .max_body_size = 512, .max_trailer_size = 256};

inline void describe_fields(const Headers& headers, std::string& log) {
    for (const Field field : headers) {
        log += std::format(" [{}={}]", field.name, field.value);
    }
}

template <class Parser>
void describe_head(const Parser& parser, std::string& log) {
    if constexpr (std::is_same_v<Parser, RequestParser>) {
        const Request& request = parser.request();
        log += std::format("head {} {} {}", request.method, request.target,
                           to_string(request.version));
        describe_fields(request.headers, log);
    } else {
        const Response& response = parser.response();
        log += std::format("head {} {} {}", to_string(response.version), response.status,
                           response.reason);
        describe_fields(response.headers, log);
    }
    log += std::format(" keep_alive={} chunked={} length={}\n", parser.keep_alive(),
                       parser.chunked(), parser.content_length().value_or(~std::uint64_t{0}));
}

// Feeds `input` in pieces of `piece_size` bytes (> 0); with `finish`, ends with finish().
// Checks the contract on the way: consumption, non-empty body pieces, the body limit.
template <class Parser>
std::string transcript(Parser& parser, std::string_view input, std::size_t piece_size,
                       bool finish) {
    DEGITX_CHECK(piece_size > 0);
    std::string log;
    std::string body;
    const auto flush_body = [&] {
        if (!body.empty()) {
            log += std::format("body {}\n", body);
            body.clear();
        }
    };
    std::uint64_t message_body = 0;
    for (;;) {
        std::string_view piece = input.substr(0, piece_size);
        input.remove_prefix(piece.size());
        for (;;) {
            if constexpr (std::is_same_v<Parser, ResponseParser>) {
                if (parser.upgraded()) {
                    flush_body();
                    log += std::format("upgraded, {} bytes left\n", piece.size() + input.size());
                    return log;
                }
            }
            const Result<ParseResult> step = parser.parse(piece);
            if (!step) {
                flush_body();
                log += std::format("error {}\n", to_string(step.error().code()));
                return log;
            }
            DEGITX_CHECK(step->consumed <= piece.size());
            piece.remove_prefix(step->consumed);
            switch (step->status) {
            case ParseStatus::need_more:
                DEGITX_CHECK(piece.empty());
                break;
            case ParseStatus::head:
                flush_body();
                describe_head(parser, log);
                message_body = 0;
                continue;
            case ParseStatus::body:
                DEGITX_CHECK(!step->body.empty());
                message_body += step->body.size();
                DEGITX_CHECK(message_body <= kLimits.max_body_size);
                body.append(step->body);
                continue;
            case ParseStatus::complete:
                flush_body();
                log += "complete";
                describe_fields(parser.trailers(), log);
                log += "\n";
                continue;
            }
            break;
        }
        if (input.empty()) {
            break;
        }
    }
    flush_body();
    if (finish) {
        const Result<bool> end = parser.finish();
        log += end ? std::format("finish {}\n", *end)
                   : std::format("finish error {}\n", to_string(end.error().code()));
    }
    return log;
}

} // namespace degitx::http::fuzz
