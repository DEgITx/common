#pragma once

// Feeds input to an HTTP parser in pieces of a given size and records what it reports as one
// string, so runs with different splits can be compared.

#include <degitx/http/parser.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <type_traits>

namespace degitx::http::test {

inline std::string describe(const Request& request) {
    std::string text =
        std::format("{} {} {}", request.method, request.target, to_string(request.version));
    for (const Field field : request.headers) {
        text += std::format(" [{}={}]", field.name, field.value);
    }
    return text;
}

inline std::string describe(const Response& response) {
    std::string text =
        std::format("{} {} '{}'", to_string(response.version), response.status, response.reason);
    for (const Field field : response.headers) {
        text += std::format(" [{}={}]", field.name, field.value);
    }
    return text;
}

inline std::string describe_trailers(const Headers& trailers) {
    std::string text;
    for (const Field field : trailers) {
        text += std::format(" [{}={}]", field.name, field.value);
    }
    return text;
}

// One line per event: "head ...", "body:<the pieces joined>", "complete <trailers>",
// "keep-alive", "error:<code>", "rest:<bytes after an upgrade>".
template <class Parser>
std::string run(Parser& parser, std::string_view input, std::size_t piece_size) {
    std::string log;
    std::string body;
    const auto flush_body = [&] {
        if (!body.empty()) {
            log += std::format("body:{}\n", body);
            body.clear();
        }
    };
    for (;;) {
        std::string_view piece = input.substr(0, piece_size);
        input.remove_prefix(piece.size());
        for (;;) {
            if constexpr (std::is_same_v<Parser, ResponseParser>) {
                if (parser.upgraded()) {
                    flush_body();
                    log += std::format("rest:{}\n", piece.size() + input.size());
                    return log;
                }
            }
            const Result<ParseResult> step = parser.parse(piece);
            if (!step) {
                flush_body();
                // As the enumerator is spelled: "parse_error".
                std::string code(to_string(step.error().code()));
                std::ranges::replace(code, ' ', '_');
                log += std::format("error:{}\n", code);
                return log;
            }
            piece.remove_prefix(step->consumed);
            if (step->status == ParseStatus::need_more) {
                EXPECT_TRUE(piece.empty());
                break;
            }
            if (step->status == ParseStatus::body) {
                EXPECT_FALSE(step->body.empty());
                body.append(step->body);
                continue;
            }
            flush_body();
            if (step->status == ParseStatus::head) {
                if constexpr (std::is_same_v<Parser, RequestParser>) {
                    log += "head " + describe(parser.request()) + "\n";
                } else {
                    log += "head " + describe(parser.response()) + "\n";
                }
                log += parser.keep_alive() ? "keep-alive\n" : "close\n";
            } else {
                log += "complete" + describe_trailers(parser.trailers()) + "\n";
            }
        }
        if (input.empty()) {
            break;
        }
    }
    flush_body();
    return log;
}

// The log of parsing `input` at once, after checking that every split into equal pieces gives
// the same log.
template <class Parser>
std::string run_every_split(std::string_view input, const ParserLimits& limits = {},
                            std::string_view request_method = "GET") {
    const auto fresh = [&] {
        Parser parser(limits);
        if constexpr (std::is_same_v<Parser, ResponseParser>) {
            parser.set_request_method(request_method);
        }
        return parser;
    };
    Parser whole = fresh();
    const std::string expected = run(whole, input, input.size() + 1);
    for (std::size_t piece = 1; piece <= input.size(); ++piece) {
        Parser parser = fresh();
        const std::string log = run(parser, input, piece);
        if (log != expected) {
            ADD_FAILURE() << "pieces of " << piece << " bytes:\n"
                          << log << "at once:\n"
                          << expected;
            break;
        }
    }
    return expected;
}

} // namespace degitx::http::test
