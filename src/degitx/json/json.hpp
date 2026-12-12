#pragma once

// degitx::json: everything at once. See the individual headers:
//   reader.hpp   parse_sax, ParseOptions, the Handler concept (streaming parser)
//   value.hpp    Value, Array, Object, Member, json::array(), json::object()
//   parse.hpp    parse() into a Value
//   patch.hpp    merge_patch() (RFC 7396)
//   writer.hpp   Writer, write(), WriteOptions
//   pointer.hpp  find_pointer() (RFC 6901)

#include <degitx/json/parse.hpp>
#include <degitx/json/patch.hpp>
#include <degitx/json/pointer.hpp>
#include <degitx/json/reader.hpp>
#include <degitx/json/value.hpp>
#include <degitx/json/writer.hpp>
