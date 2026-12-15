#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <stdexcept>
#include <vector>

// Spotify Basic Pitch 0.4.0, saved_models/icassp_2022/nmp.onnx
inline void verifyBasicPitch(std::vector<unsigned char> &data) {
    const unsigned char expected[] = {0x2c, 0x3c, 0x1d, 0x14, 0x4b, 0xfa, 0x61, 0xad, 0x23, 0x6e, 0x92,
                                      0xe1, 0x69, 0xc1, 0x35, 0x35, 0xc8, 0x80, 0x46, 0x9a, 0x12, 0xa0,
                                      0x47, 0xd4, 0xe7, 0x34, 0x51, 0xf2, 0xc0, 0x59, 0xa0, 0xec};
    BCRYPT_ALG_HANDLE alg{};
    unsigned char digest[32]{};
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))
        throw std::runtime_error("SHA256 unavailable");
    auto err = BCryptHash(alg, nullptr, 0, data.data(), ULONG(data.size()), digest, 32);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (err || !std::equal(digest, digest + 32, expected))
        throw std::runtime_error("Invalid model");
}
