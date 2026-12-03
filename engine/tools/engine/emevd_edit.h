// SPDX-License-Identifier: GPL-3.0-or-later
// A map's event script (Bloodborne EMEVD: little endian, 64-bit, version 0xCC), decompressed, edited in place: an
// event gets a new body or a new event is added. New instructions and arguments go at the end of their tables, and
// every header offset after an insertion moves with it; nothing else in the file changes, so the events not named
// stay byte-identical. The same method as tools/randomizer/emevd.py, which writes the randomizer's worlds.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace emevd_edit {

using Bytes = std::vector<std::uint8_t>;

struct Instr {
    std::int32_t bank = 0, id = 0;
    std::vector<std::int32_t> words;  // the argument bytes as 32-bit words (EMEVD pads each to 4)
    bool operator==(const Instr&) const = default;
};

class File {
public:
    static std::optional<File> Read(Bytes data, std::string* why);
    const Bytes& Data() const { return data_; }

    bool Has(std::int64_t event) const { return At(event) >= 0; }
    std::vector<std::int64_t> Events() const;  // in table order
    std::vector<Instr> Body(std::int64_t event) const;
    std::int64_t Params(std::int64_t event) const;   // the event's parameter entries (a template's)
    std::int64_t Restart(std::int64_t event) const;  // the event's end behaviour (0: ends for good)

    // The event now runs these instructions. Refused for an event with parameters: their instruction indices would
    // move (the events edited here have none).
    bool SetBody(std::int64_t event, const std::vector<Instr>& body, std::string* why);
    // A new event in id order, with no parameters.
    bool AddEvent(std::int64_t event, std::int64_t restart, const std::vector<Instr>& body, std::string* why);

private:
    Bytes data_;
    std::int64_t Q(std::size_t at) const;
    void PutQ(std::size_t at, std::int64_t value);
    std::int64_t At(std::int64_t event) const;  // the event record's offset, or -1
    void Insert(std::size_t at, const Bytes& blob, std::size_t owner);  // owner: the header offset of the table it goes into
    std::int64_t StoreArgs(const std::vector<std::int32_t>& words);
    std::int64_t StoreInstructions(const std::vector<Instr>& body);
};

// Instructions whose first byte counts the lines they skip (EMEDF: the SKIP family).
bool IsSkip(const Instr& i);

}
