// SPDX-License-Identifier: CC0-1.0
#pragma once
#include <array>
#include <cstdint>
#include <istream>
#include <optional>
#include <ostream>
#include <span>
#include <stdexcept>
#include <vector>

namespace gamepad::drh_record {
inline constexpr unsigned Width = 864, Height = 480;
inline constexpr std::size_t PictureBytes = Width*Height*3/2, MaxEncodedBytes = 512*1024;
using Chunks = std::array<std::span<const std::uint8_t>,5>;
struct Record {
    bool idr;
    std::array<std::vector<std::uint8_t>,5> chunks;
    Chunks View() const {
        Chunks result{};
        for (std::size_t i=0; i<chunks.size(); ++i) result[i]=chunks[i];
        return result;
    }
};

inline void Write(std::ostream& out, bool idr, const Chunks& chunks) {
    std::array<std::uint8_t,28> header{'G','P','E','1',static_cast<std::uint8_t>(idr)};
    std::size_t total=0;
    for (std::size_t i=0; i<chunks.size(); ++i) {
        const auto size=chunks[i].size();
        if (!size || size>MaxEncodedBytes-total) throw std::runtime_error("Invalid DRH chunk size");
        total+=size;
        for (unsigned b=0; b<4; ++b) header[8+i*4+b]=static_cast<std::uint8_t>(size>>(8*b));
    }
    out.write(reinterpret_cast<const char*>(header.data()),header.size());
    for (const auto chunk : chunks)
        out.write(reinterpret_cast<const char*>(chunk.data()),static_cast<std::streamsize>(chunk.size()));
    if (!out) throw std::runtime_error("DRH output write failed");
}

inline std::optional<Record> Read(std::istream& in) {
    std::array<std::uint8_t,28> header{};
    if (!in.read(reinterpret_cast<char*>(header.data()),header.size())) {
        if (in.eof() && !in.bad() && in.gcount()==0) return std::nullopt;
        throw std::runtime_error("Truncated DRH record header");
    }
    if (header[0]!='G' || header[1]!='P' || header[2]!='E' || header[3]!='1' ||
        header[4]>1 || header[5] || header[6] || header[7])
        throw std::runtime_error("Invalid DRH record header");
    std::array<std::size_t,5> sizes{};
    std::size_t total=0;
    for (std::size_t i=0; i<sizes.size(); ++i) {
        for (unsigned b=0; b<4; ++b) sizes[i]|=std::size_t{header[8+i*4+b]}<<(8*b);
        if (!sizes[i] || sizes[i]>MaxEncodedBytes-total) throw std::runtime_error("Invalid DRH record length");
        total+=sizes[i];
    }
    Record record{header[4]!=0,{}};
    for (std::size_t i=0; i<sizes.size(); ++i) {
        auto& chunk=record.chunks[i];
        chunk.resize(sizes[i]);
        if (!in.read(reinterpret_cast<char*>(chunk.data()),static_cast<std::streamsize>(chunk.size())))
            throw std::runtime_error("Truncated DRH chunk");
    }
    return record;
}
}
