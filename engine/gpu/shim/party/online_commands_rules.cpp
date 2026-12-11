// SPDX-License-Identifier: GPL-3.0-or-later
#include "party/online_commands_rules.h"

#include <algorithm>
#include <cmath>

namespace party::online::commands {

bool ValidQueue(const std::string& q) {
    if (q.size() < 8 || q.size() > 32) return false;
    return std::all_of(q.begin(), q.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

static bool WholeSeq(const json::Value* v) {
    return v && v->type == json::Value::Type::Number && v->number >= 1 && v->number <= kMaxSeq &&
           v->number == std::floor(v->number);
}

static bool HasAction(const json::Value& v) {
    const auto* action = v.find("action");
    return action && action->type == json::Value::Type::String;
}

std::vector<json::Value> Take(const json::Value& file, Cursor& cursor) {
    std::vector<json::Value> out;
    if (file.type != json::Value::Type::Object) return out;
    const auto* cmds = file.find("cmds");
    if (!cmds) {
        if (HasAction(file)) out.push_back(file);  // a legacy single command
        return out;
    }
    const auto* q = file.find("q");
    if (cmds->type != json::Value::Type::Array || !q || q->type != json::Value::Type::String || !ValidQueue(q->string))
        return out;
    if (q->string != cursor.queue) {
        cursor.queue = q->string;
        cursor.seq = 0;
    }
    std::vector<const json::Value*> picked;
    for (const auto& entry : cmds->array) {
        if (picked.size() >= kMaxCommands) break;
        if (entry.type != json::Value::Type::Object || !HasAction(entry)) continue;
        const auto* seq = entry.find("seq");
        if (!WholeSeq(seq) || seq->number <= cursor.seq) continue;
        picked.push_back(&entry);
    }
    std::stable_sort(picked.begin(), picked.end(),
                     [](const json::Value* a, const json::Value* b) { return a->find("seq")->number < b->find("seq")->number; });
    double last = cursor.seq;
    for (const auto* entry : picked) {
        const double seq = entry->find("seq")->number;
        if (seq <= last) continue;  // the same seq twice in one file
        out.push_back(*entry);
        last = seq;
    }
    cursor.seq = last;
    return out;
}

Cursor FromStatus(const json::Value& status) {
    Cursor cursor;
    if (status.type != json::Value::Type::Object) return cursor;
    const auto* q = status.find("cmd_q");
    const auto* seq = status.find("cmd_seq");
    if (!q || q->type != json::Value::Type::String || !ValidQueue(q->string) || !WholeSeq(seq)) return cursor;
    cursor.queue = q->string;
    cursor.seq = seq->number;
    return cursor;
}

void Ack(json::Value& status, const Cursor& cursor) {
    status.set("cmd_q", cursor.queue);
    status.set("cmd_seq", cursor.seq);
}

}  // namespace party::online::commands
