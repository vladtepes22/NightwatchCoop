// SPDX-License-Identifier: GPL-3.0-or-later
#include "emevd_edit.h"

#include <algorithm>
#include <cstring>

namespace emevd_edit {
namespace {
// Header (DATA, every 1.09 map): 0x10 event count, 0x18 events, 0x20 instruction count, 0x28 instructions, 0x38 and
// 0x48 two empty tables, 0x50 parameter count, 0x58 parameters, 0x60 linked files count, 0x68 linked files, 0x70
// argument bytes, 0x78 arguments, 0x80 string bytes, 0x88 strings. Events 0x30 bytes, instructions 0x20, parameters 0x20.
constexpr std::size_t kHeader = 0x90, kEvent = 0x30, kInstruction = 0x20;
constexpr std::size_t kTables[] = {0x18, 0x28, 0x38, 0x48, 0x58, 0x68, 0x78, 0x88};

bool Fail(std::string* why, const char* reason) {
    if (why) *why = reason;
    return false;
}
}

bool IsSkip(const Instr& i) {
    if (i.bank == 1000) return i.id == 1 || i.id == 3 || i.id == 5 || i.id == 7;
    if (i.bank == 1003) return i.id == 1 || i.id == 3 || i.id == 5 || i.id == 7 || i.id == 9 || i.id == 11 || i.id == 14;
    return false;
}

std::int64_t File::Q(std::size_t at) const {
    std::int64_t v;
    std::memcpy(&v, data_.data() + at, 8);
    return v;
}
void File::PutQ(std::size_t at, std::int64_t value) { std::memcpy(data_.data() + at, &value, 8); }

std::optional<File> File::Read(Bytes data, std::string* why) {
    const auto fail = [&](const char* reason) -> std::optional<File> {
        Fail(why, reason);
        return std::nullopt;
    };
    if (data.size() < kHeader || std::memcmp(data.data(), "EVD\0", 4) != 0 || data[5] != 0xff || data[8] != 0xcc)
        return fail("not a 64-bit Bloodborne event script");
    File f;
    f.data_ = std::move(data);
    std::uint32_t size;
    std::memcpy(&size, f.data_.data() + 0xc, 4);
    if (size != f.data_.size()) return fail("the event script's size is not its header's");
    for (const std::size_t t : kTables) {
        const std::int64_t at = f.Q(t);
        if (at < std::int64_t(kHeader) || at > std::int64_t(f.data_.size())) return fail("an event table outside the file");
    }
    const std::int64_t events = f.Q(0x10), instructions = f.Q(0x20), args = f.Q(0x70);
    if (events < 0 || f.Q(0x18) + events * std::int64_t(kEvent) > std::int64_t(f.data_.size()) || instructions < 0 ||
        f.Q(0x28) + instructions * std::int64_t(kInstruction) > std::int64_t(f.data_.size()) || args < 0 ||
        f.Q(0x78) + args > std::int64_t(f.data_.size()))
        return fail("an event table runs past the file");
    for (const std::int64_t e : f.Events()) {
        const std::int64_t at = f.At(e), n = f.Q(at + 8), first = f.Q(at + 0x10);
        if (n < 0 || first < 0 || first % kInstruction || first / std::int64_t(kInstruction) + n > instructions)
            return fail("an event's instructions outside their table");
        for (std::int64_t k = 0; k < n; ++k) {
            const std::size_t o = std::size_t(f.Q(0x28) + first) + std::size_t(k) * kInstruction;
            const std::int64_t length = f.Q(o + 8), offset = f.Q(o + 0x10);
            if (length < 0 || length % 4 || (length && (offset < 0 || offset + length > args)))
                return fail("an instruction's arguments outside their table");
        }
    }
    return f;
}

std::vector<std::int64_t> File::Events() const {
    std::vector<std::int64_t> out;
    for (std::int64_t k = 0; k < Q(0x10); ++k) out.push_back(Q(std::size_t(Q(0x18) + k * std::int64_t(kEvent))));
    return out;
}

std::int64_t File::At(std::int64_t event) const {
    for (std::int64_t k = 0; k < Q(0x10); ++k) {
        const std::int64_t at = Q(0x18) + k * std::int64_t(kEvent);
        if (Q(std::size_t(at)) == event) return at;
    }
    return -1;
}

std::vector<Instr> File::Body(std::int64_t event) const {
    std::vector<Instr> out;
    const std::int64_t at = At(event);
    if (at < 0) return out;
    const std::int64_t n = Q(std::size_t(at + 8)), first = Q(std::size_t(at + 0x10));
    for (std::int64_t k = 0; k < n; ++k) {
        const std::size_t o = std::size_t(Q(0x28) + first + k * std::int64_t(kInstruction));
        Instr i;
        std::memcpy(&i.bank, data_.data() + o, 4);
        std::memcpy(&i.id, data_.data() + o + 4, 4);
        const std::int64_t length = Q(o + 8), offset = Q(o + 0x10);
        i.words.resize(std::size_t(length / 4));
        if (length) std::memcpy(i.words.data(), data_.data() + Q(0x78) + offset, std::size_t(length));
        out.push_back(std::move(i));
    }
    return out;
}

std::int64_t File::Params(std::int64_t event) const {
    const std::int64_t at = At(event);
    return at < 0 ? 0 : Q(std::size_t(at + 0x18));
}
std::int64_t File::Restart(std::int64_t event) const {
    const std::int64_t at = At(event);
    return at < 0 ? 0 : Q(std::size_t(at + 0x28));
}

void File::Insert(std::size_t at, const Bytes& blob, std::size_t owner) {
    data_.insert(data_.begin() + std::ptrdiff_t(at), blob.begin(), blob.end());
    for (const std::size_t t : kTables)  // the tables behind it move; the one it goes into stays (empty or not)
        if (t != owner && Q(t) >= std::int64_t(at)) PutQ(t, Q(t) + std::int64_t(blob.size()));
    const auto size = std::uint32_t(data_.size());
    std::memcpy(data_.data() + 0xc, &size, 4);
}

std::int64_t File::StoreArgs(const std::vector<std::int32_t>& words) {
    Bytes blob(words.size() * 4);
    if (!words.empty()) std::memcpy(blob.data(), words.data(), blob.size());
    blob.resize((blob.size() + 7) / 8 * 8);
    const std::int64_t size = Q(0x70);
    Insert(std::size_t(Q(0x78) + size), blob, 0x78);
    PutQ(0x70, size + std::int64_t(blob.size()));
    return size;
}

std::int64_t File::StoreInstructions(const std::vector<Instr>& body) {
    Bytes records;
    for (const Instr& i : body) {
        const std::int64_t offset = i.words.empty() ? 0 : StoreArgs(i.words), length = std::int64_t(i.words.size() * 4), layer = -1;
        const std::size_t o = records.size();
        records.resize(o + kInstruction);
        std::memcpy(records.data() + o, &i.bank, 4);
        std::memcpy(records.data() + o + 4, &i.id, 4);
        std::memcpy(records.data() + o + 8, &length, 8);
        std::memcpy(records.data() + o + 0x10, &offset, 8);
        std::memcpy(records.data() + o + 0x18, &layer, 8);
    }
    const std::int64_t first = Q(0x20) * std::int64_t(kInstruction);
    Insert(std::size_t(Q(0x28) + first), records, 0x28);
    PutQ(0x20, Q(0x20) + std::int64_t(body.size()));
    return first;
}

bool File::SetBody(std::int64_t event, const std::vector<Instr>& body, std::string* why) {
    if (!Has(event)) return Fail(why, "an event to edit is missing");
    if (Params(event)) return Fail(why, "an event to edit has parameters");
    const std::int64_t first = StoreInstructions(body), at = At(event);
    PutQ(std::size_t(at + 8), std::int64_t(body.size()));
    PutQ(std::size_t(at + 0x10), first);
    return true;
}

bool File::AddEvent(std::int64_t event, std::int64_t restart, const std::vector<Instr>& body, std::string* why) {
    if (Has(event)) return Fail(why, "a new event's id is taken");
    const std::vector<std::int64_t> ids = Events();
    const std::int64_t place = std::count_if(ids.begin(), ids.end(), [&](std::int64_t e) { return e < event; });
    Bytes record(kEvent, 0);
    std::memcpy(record.data(), &event, 8);
    std::memcpy(record.data() + 0x28, &restart, 8);
    Insert(std::size_t(Q(0x18) + place * std::int64_t(kEvent)), record, 0x18);
    PutQ(0x10, Q(0x10) + 1);
    return SetBody(event, body, why);
}

}
