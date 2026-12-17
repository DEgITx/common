# Third-party notices

degitx common is MIT-licensed (see `LICENSE`). Code ported from other projects keeps its
original license notice in the file header and is listed here.

## rapidhash

Used in: `src/degitx/core/hash.hpp` (`hash_bytes`), ported from rapidhash V3
(https://github.com/Nicoshev/rapidhash), which is based on wyhash by Wang Yi.

```
Copyright (C) 2025 Nicolas De Carli

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## xoshiro256++ and SplitMix64

Used in: `src/degitx/core/random.hpp` (`Xoshiro256PlusPlus`, `SplitMix64`), reimplemented from
the reference code by David Blackman and Sebastiano Vigna (https://prng.di.unimi.it/), which is
dedicated to the public domain under CC0 1.0. No notice is required; listed for attribution.

## Project Wycheproof test vectors

Used in: `tests/crypto/vectors/` (tests only; nothing of it is compiled into the library). The
X25519 and ChaCha20-Poly1305 vectors of Project Wycheproof (https://github.com/C2SP/wycheproof),
converted to C++ initializer lists by `wycheproof_to_inc.py`. Licensed under the Apache License,
Version 2.0; the full text is `tests/crypto/vectors/LICENSE-wycheproof`.
