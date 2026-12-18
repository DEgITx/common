#pragma once

// degitx::bencode: BEP 3 encoding, as used by BitTorrent metainfo and the DHT's KRPC messages.
//   document.hpp  decode() into a zero-copy Document, Node, DecodeOptions
//   writer.hpp    Writer: streaming, canonical output

#include <degitx/bencode/document.hpp>
#include <degitx/bencode/writer.hpp>
