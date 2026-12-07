// SPDX-License-Identifier: MIT
// gate: binder definitions (the Content code front end of mods built for the Gate: their waiting Content writes land as registry edits, a refused one as a store layer in the code band)
// kiln.content, the Gate (lane G4): the old code APIs as front-ends for mods built for the Gate (code_frontend.h).
#include "code_frontend.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <mutex>
#include <tuple>

#include "content.h"
#include "registry/live_table.h"
#include "registry_live.h"
#include "services/kiln_registry_live.h"

namespace kc::codefront {

namespace {

using json = nlohmann::json;
using Key = std::tuple<std::string, std::string, std::string>;  // (registry, entry, field)

// fix-gate-writes: a write that waits for its owner's turn (defer)
struct Waiting {
    json op;
    uint64_t order = 0;  // when the field's first waiting write was made: past the cap / refused alone in this order (land)
    Fallback fallback;
};
struct Owner {
    std::string mod;
    uint64_t handle = 0;  // its retained MANUAL live change
    std::map<Key, json> edits;  // (registry, entry, field) -> op
    std::map<Key, Waiting> waiting;  // fix-gate-writes: its deferred writes, none in the registry yet
    uint64_t last = 0;               // fix-gate-writes: its last deferred write's order (owners land in this order)
    // gate-writes-loops: where its waiting writes land, (registry, lower-case entry) -> the bytes in it, and how many of them another
    // entry's values can depend on (a field another field's binding reads, a glob entry): a read can see them (settle_read)
    std::map<std::pair<std::string, std::string>, std::vector<Spot>> spots;
    size_t linked = 0;
};
std::map<KilnOwner, Owner> g_owners;  // under store_mutex
size_t g_waiting = 0;                 // owners with deferred writes, under store_mutex
uint64_t g_order = 0;                 // under store_mutex
thread_local bool tl_landing = false;  // this thread lands deferred writes now: the store's lock inside it does not again

// How a turn went: it landed, the registry takes no change now (begin), or it refused the edits (nothing of them applies; the earlier
// change stays).
enum class Turn { Landed, Closed, Refused };

// The owner's edits as one IR document, committed in one turn in place of its earlier change (registry_live_replace), so its
// layer of each field is the last write. Not Landed + *why: the registry refused it (nothing of it applies; the earlier change stays).
// *refused (fix-gate-writes): the edits the registry named in its rows, by key, with their reasons: the submit's of a refused turn, the
// ones a landed turn's composition left out or skipped.
Turn commit(KilnOwner owner, Owner& o, const std::map<Key, json>& edits, std::string* why, std::map<Key, std::string>* refused = nullptr) {
    if (edits.empty()) {
        if (o.handle) {
            RegistryLiveReply r;
            registry_live_revert(owner, o.handle, &r);
            o.handle = 0;
        }
        o.edits.clear();
        return Turn::Landed;
    }
    json list = json::array();
    std::vector<const Key*> keys;  // the edits' n
    for (const auto& [where, op] : edits) {
        list.push_back({{"registry", std::get<0>(where)}, {"select", {{"id", std::get<1>(where)}}}, {"field", std::get<2>(where)}, {"op", op}});
        keys.push_back(&where);
    }
    const auto name = [&](uint32_t n, const std::string& reason) {
        if (refused && n < keys.size()) refused->emplace(*keys[n], reason);
    };
    const std::string ir = json{{"ir", 1}, {"mod", o.mod}, {"stage", "alter"}, {"source", "code: " + owner_label(owner)}, {"edits", list}}.dump();
    uint64_t h = 0;
    RegistryLiveReply reply;
    if (const KilnResult rc = registry_live_begin(owner, o.mod, KILN_REGISTRY_LIVE_MANUAL, &h); rc != KILN_OK)
        return *why = "the registry takes no change now (" + std::to_string(rc) + ")", Turn::Closed;
    std::string report;
    if (registry_live_submit(owner, h, ir, &reply, &report) != KILN_OK || reply.refused || !reply.accepted) {
        RegistryLiveReply ignored;
        registry_live_revert(owner, h, &ignored);
        const auto r = json::parse(report, nullptr, false);
        *why = "the registry refused it";
        if (r.is_object() && r.contains("refused") && r["refused"].is_array() && !r["refused"].empty() && r["refused"][0].contains("reason"))
            *why = r["refused"][0]["reason"].get<std::string>();
        // its "refused" rows only: a "skipped" one is a client-only field on a server (registry::CLIENT_ONLY_SKIP_REASON), the
        // owner's edit all the same, never a refusal (review-gate-writes)
        if (r.is_object() && r.contains("refused") && r["refused"].is_array())
            for (const auto& row : r["refused"])
                if (row.is_object() && row.contains("n") && row["n"].is_number_unsigned() && row.contains("reason") && row["reason"].is_string())
                    name(row["n"].get<uint32_t>(), row["reason"].get<std::string>());
        return Turn::Refused;
    }
    KilnResult rc = KILN_OK;
    if (o.handle) {
        RegistryLiveTurn turn;
        turn.commit = {{owner, h}}, turn.replaced = {{owner, o.handle}};
        std::vector<RegistryLiveReply> replies;
        rc = registry_live_replace(turn, &replies);
        if (rc == KILN_OK && !replies.empty()) reply = replies[0];
        if (rc != KILN_OK) rc = registry_live_commit(owner, h, &reply);  // the earlier change went with a reload: this one alone
    } else {
        rc = registry_live_commit(owner, h, &reply);
    }
    if (rc != KILN_OK) {
        // review-gate-writes: no turn was taken (a registry transaction under way on this thread, another thread, the owner revoked):
        // its draft goes (an owner's 16 open drafts, everyone's 64: begin refuses then), and the writes are not each tried again
        RegistryLiveReply ignored;
        registry_live_revert(owner, h, &ignored);
        return *why = "the registry did not apply it (" + std::to_string(rc) + ")", Turn::Closed;
    }
    if (reply.outcome != RegistryLiveOutcome::Applied && reply.outcome != RegistryLiveOutcome::PendingWorld)
        return *why = reply.reason.empty() ? "the registry did not apply it (" + std::to_string(rc) + ")" : reply.reason, Turn::Refused;
    o.handle = h;
    o.edits = edits;
    if (refused)
        for (const auto& [n, reason] : registry_live_change_refused(owner, h)) name(n, reason);
    return Turn::Landed;
}

// fix-gate-writes: the owner's deferred writes land in one turn with its earlier edits (the store's lock held). A write the registry
// refuses ends in the code band (its fallback), as it did refused alone: one past the registry's edits-per-call cap (a new field past
// it, in the order made: registry/ir.cpp refuse_over_cap), one the turn's rows name (the turn goes again without it), one a landed
// turn left out; a refused turn whose rows name none of them: each alone, in the order made, as before the deferral.
void land(KilnOwner owner, Owner& o) {
    if (o.waiting.empty()) return;
    --g_waiting;
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::pair<Key, Waiting>> ws;
    for (auto& [k, w] : o.waiting) ws.emplace_back(k, std::move(w));
    o.waiting.clear(), o.spots.clear(), o.linked = 0;
    std::sort(ws.begin(), ws.end(), [](const auto& a, const auto& b) { return a.second.order < b.second.order; });
    const size_t made = ws.size();
    size_t fell = 0, turns = 0;
    const auto fall = [&fell](Waiting& w, const std::string& why) {
        if (w.fallback) w.fallback(why);
        ++fell;
    };
    if (const auto schema = registry_live_schema()) {
        std::map<std::string, size_t> count;
        for (const auto& [k, op] : o.edits) ++count[std::get<0>(k)];
        std::erase_if(ws, [&](auto& kw) {
            const std::string& r = std::get<0>(kw.first);
            if (o.edits.count(kw.first)) return false;  // a field it has an edit of already: no more edits
            const auto* spec = schema->registry(r);
            const size_t cap = spec ? spec->edits_per_call : 4096u;
            if (++count[r] <= cap) return false;
            fall(kw.second, r + ": " + std::to_string(cap + 1) + " edits in one call, over this registry's cap of " + std::to_string(cap) +
                                " edits per call; the call is refused whole and nothing of it was applied (split the edits over the entry "
                                "point's phases or over several calls)");  // registry/ir.cpp refuse_over_cap's reason for it alone
            return true;
        });
    }
    std::string why;
    while (!ws.empty()) {
        auto edits = o.edits;
        for (const auto& [k, w] : ws) edits[k] = w.op;
        std::map<Key, std::string> refused;
        ++turns;
        const Turn t = commit(owner, o, edits, &why, &refused);
        if (t == Turn::Closed) {
            for (auto& [k, w] : ws) fall(w, why);
            break;
        }
        if (t == Turn::Landed) {
            for (auto& [k, w] : ws)
                if (const auto it = refused.find(k); it != refused.end()) o.edits.erase(k), fall(w, it->second);
            break;
        }
        const size_t before = ws.size();
        std::erase_if(ws, [&](auto& kw) {
            const auto it = refused.find(kw.first);
            if (it == refused.end()) return false;
            fall(kw.second, it->second);
            return true;
        });
        if (ws.size() != before) continue;
        bool closed = false;  // review-gate-writes: the registry takes no turn now: the rest as well, not each tried again
        for (auto& [k, w] : ws) {  // a refusal no row names: each write alone, in the order made (one turn each, as before)
            if (closed) {
                fall(w, why);
                continue;
            }
            auto one = o.edits;
            one[k] = w.op;
            ++turns;
            const Turn alone = commit(owner, o, one, &why);
            if (alone != Turn::Landed) fall(w, why);
            closed = alone == Turn::Closed;
        }
        break;
    }
    if (fell) {
        std::string err;
        store_flush(&err);
        if (!err.empty()) LOGW("content: %s: deferred writes in the code band: %s", o.mod.c_str(), err.c_str());
    }
    if (made >= 64 || fell)
        LOGI("content: %s (built for the Gate): %zu deferred Content write(s) landed in %zu registry turn(s), %zu in the code band, in %.1f ms",
             o.mod.c_str(), made, turns, fell, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

// Every owner's deferred writes (only: that owner's), but except's, land; the lock held or not.
void land_all(KilnOwner only, KilnOwner except) {
    struct Mark {
        bool prev = tl_landing;
        Mark() { tl_landing = true; }
        ~Mark() { tl_landing = prev; }
    } mark;
    {
        std::lock_guard lock(store_mutex());
        if (!g_waiting) return store_settle_due(false);
        if (std::none_of(g_owners.begin(), g_owners.end(), [&](const auto& kv) {
                return !kv.second.waiting.empty() && (!only || kv.first == only) && kv.first != except;
            }))
            return;  // only the writing owner's wait (its own next write)
    }
    if (!store_locked_here()) registry_live_ensure_base();  // before the lock (review4 NS1), as set
    std::lock_guard lock(store_mutex());
    std::vector<std::pair<uint64_t, KilnOwner>> due;  // the owner that wrote last lands last, its layer on top (one turn each wrote)
    for (const auto& [owner, o] : g_owners)
        if (!o.waiting.empty() && (!only || owner == only) && owner != except) due.emplace_back(o.last, owner);
    std::sort(due.begin(), due.end());
    for (const auto& [last, owner] : due)
        if (const auto it = g_owners.find(owner); it != g_owners.end()) land(owner, it->second);
    if (!g_waiting) store_settle_due(false);
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    return s;
}

bool numeric_selector(const std::string& sel) {
    if (sel.empty()) return true;
    if (sel.size() > 2 && sel[0] == '0' && (sel[1] == 'x' || sel[1] == 'X')) return true;
    return std::all_of(sel.begin(), sel.end(), [](char c) { return c >= '0' && c <= '9'; });
}

}  // namespace

bool gate_owner(KilnOwner owner, std::string* mod) {
    std::string m;
    if (registry::stage::bound_owner(owner, &m) != KILN_OK || m.empty()) return false;
    if (registry_live_generation(m) != 1) return false;
    if (mod) *mod = m;
    return true;
}

bool set(KilnOwner owner, const std::string& mod, const std::string& registry, const std::string& entry, const std::string& path,
         const ojson& value, std::string* why) {
    std::string field;
    json kiln;
    if (!registry_live_content_field(registry, path, json::parse(value.dump()), &field, &kiln, why)) return false;
    // review of G4: a base that waits for a first use is prepared before the lock (review4 NS1), never inside it
    if (!store_locked_here()) registry_live_ensure_base();
    std::lock_guard lock(store_mutex());
    Owner& o = g_owners[owner];
    o.mod = mod;
    land(owner, o);  // fix-gate-writes: its deferred writes first, in the order made
    auto edits = o.edits;
    edits[{registry, entry, field}] = kiln;
    return commit(owner, o, edits, why) == Turn::Landed;
}

bool defer(KilnOwner owner, const std::string& mod, const std::string& registry, const std::string& entry, const std::string& path,
           const ojson& value, Spot spot, Fallback fallback, std::string* why) {
    const Burst burst(owner);  // the store's lock below: its own writes keep waiting (another owner's land first)
    std::string field;
    json kiln;
    if (!registry_live_content_field(registry, path, json::parse(value.dump()), &field, &kiln, why)) return false;
    std::lock_guard lock(store_mutex());
    Owner& o = g_owners[owner];
    o.mod = mod;
    if (o.waiting.empty()) ++g_waiting;
    Waiting& w = o.waiting[{registry, entry, field}];  // a later write of the field replaces the one that waits
    w.op = std::move(kiln), w.fallback = std::move(fallback);
    o.last = ++g_order;
    if (!w.order) {  // gate-writes-loops: a field it had no write of waiting: where it lands
        w.order = o.last;
        o.spots[{registry, lower(entry)}].push_back(spot);
        if (!registry_live_field_alone(registry, field) || entry.find_first_of("*?") != std::string::npos) ++o.linked;
    }
    store_settle_due(true, &settle);
    return true;
}

void flush(KilnOwner owner) { land_all(owner, 0); }

void settle() {
    if (!tl_landing && !tl_look && store_settle_due()) land_all(0, tl_burst);
}

// gate-writes-loops: what a waiting write W of owner O (field F of entry A) can change when it lands, so what a read must land it
// for. O's turn replaces O's change by one with the same edits and W (registry_live_replace) and composes, binds and writes again:
// - Composition is a fold over the changes in turn order (registry_live.cpp compose_changes): with O's change the last one composed
//   (registry_live_change_on_top), every other change composes over the same changes as before, and O's other edits over the same
//   result; an edit selects its entries by id, or by an entry's own fields (registry/compose.cpp select/where), never another's.
//   O's change not the last one: it moves above the ones after it, any entry of either can change (lands).
// - An entry made like another (AddLike) copies its source's values once, at its add (compose.cpp constructor_values), and never
//   follows it; a reference check asks only whether the entry named exists (check_references); a drop table or recipe names an
//   item by id (append_items), never by its values; gear's typed stats read the balance registry (constants), no item.
// - Binding (put_all) reads each field's own slots; a formula reads its other members (items.power and armor.*: the level range's
//   minLevel and the damage speed) and the level range's check reads both bounds (save_check): such a field is not alone
//   (registry_live_field_alone), O's change refused over it would leave whole (reject_unbound_changes): it lands at any read. A
//   field alone that the registry refuses fails the turn as O's (its row is the last, O's change on top): the turn rolls back and
//   the write ends in the code band of A (its fallback): A only.
// - The store keeps an entry's derived values (evals) by entry (store.cpp mark_entry_evals): A's MODIFIED flag and stacks, A only.
// - A glob entry selects many: lands at any read. More than one owner waiting: lands at any read (one lands under the other).
// - A turn also catches up what is not W's (a retired owner's change leaving, a game entry registered since): what the lock lands
//   anyway at the next write, Pre or Post.
bool settle_read(const char* registry, const std::string& entry, uint32_t offset, uint32_t bytes) {
    if (tl_landing || !store_settle_due()) return false;
    bool sees = false;
    {
        const Look look;  // the lock below lands nothing itself
        std::lock_guard lock(store_mutex());
        if (g_waiting > 1) {
            sees = true;
        } else if (g_waiting == 1) {
            const auto it = std::find_if(g_owners.begin(), g_owners.end(), [](const auto& kv) { return !kv.second.waiting.empty(); });
            const Owner& o = it->second;
            if (o.linked || !registry_live_change_on_top(it->first, o.handle)) {
                sees = true;
            } else if (registry) {
                const auto at = o.spots.find({registry, lower(entry)});
                if (at != o.spots.end())
                    sees = !bytes || std::any_of(at->second.begin(), at->second.end(), [&](const Spot& s) {
                        return !s.bytes || (s.offset < offset + bytes && offset < s.offset + s.bytes);
                    });
            }
        }
    }
    if (!sees) return false;
    land_all(0, tl_burst);
    return true;
}

bool reset(KilnOwner owner, const std::string& registry, const std::string& entry, const std::string& path) {
    std::string field, why;
    json kiln;
    if (!registry_live_content_field(registry, path, json(), &field, &kiln, &why)) return false;
    std::lock_guard lock(store_mutex());
    const auto it = g_owners.find(owner);
    if (it == g_owners.end()) return false;
    land(owner, it->second);  // fix-gate-writes: its deferred writes first (the reset takes the last of them off)
    auto edits = it->second.edits;
    if (!edits.erase({registry, entry, field})) return false;
    return commit(owner, it->second, edits, &why) == Turn::Landed;
}

bool set_field(KilnOwner owner, const std::string& mod, const std::string& registry, const std::string& entry, const std::string& field,
               const ojson& value, std::string* why) {
    if (!store_locked_here()) registry_live_ensure_base();  // before the lock (review4 NS1)
    std::lock_guard lock(store_mutex());
    Owner& o = g_owners[owner];
    o.mod = mod;
    land(owner, o);  // fix-gate-writes: its deferred writes first, in the order made
    auto edits = o.edits;
    edits[{registry, entry, field}] = json::parse(value.dump());
    return commit(owner, o, edits, why) == Turn::Landed;
}

size_t reset_fields(KilnOwner owner, const std::string& registry, const std::string& entry, const std::vector<std::string>& fields) {
    std::lock_guard lock(store_mutex());
    const auto it = g_owners.find(owner);
    if (it == g_owners.end()) return 0;
    land(owner, it->second);  // fix-gate-writes: its deferred writes first
    auto edits = it->second.edits;
    size_t n = 0;
    for (const std::string& f : fields) n += edits.erase({registry, entry, f});
    std::string why;
    if (!n || commit(owner, it->second, edits, &why) != Turn::Landed) return 0;
    return n;
}

void apply(KilnOwner owner, const std::string& mod, const ojson& doc, ojson* rest, size_t* n, std::vector<std::string>* kept) {
    *rest = doc;
    *n = 0;
    if (!doc.is_object()) return;
    std::map<Key, json> add;
    for (const char* section : {"items", "recipes", "loot"}) {
        if (!doc.contains(section) || !doc[section].is_object()) continue;
        ojson left = ojson::object();
        for (const auto& [sel, body] : doc[section].items()) {
            if (sel == "add" || !body.is_object() || numeric_selector(sel) || body.contains("@where")) {
                // review of G4: named as every other value that stays (BigStacks' own rule has "@where")
                if (kept && (body.is_object() || sel == "add"))
                    kept->push_back(std::string(section) + " " + sel + ": stays the code band (" +
                                    (sel == "add"               ? "a new entry is a definition: the registry's add with \"like\""
                                     : numeric_selector(sel)    ? "it names the entry by the game's number; a registry edit names it by its Kiln id or debug name"
                                                                : "@where names the game's members; a registry edit's select.where takes Kiln fields") + ")");
                left[sel] = body;
                continue;
            }
            ojson stays = ojson::object();
            bool any = false;
            for (const auto& [k, v] : body.items()) {
                if (k.empty() || k[0] == '@') {
                    stays[k] = v;
                    continue;
                }
                std::string field, why;
                json kiln;
                if (registry_live_content_field(section, k, json::parse(v.dump()), &field, &kiln, &why)) {
                    add[{section, sel, field}] = kiln;
                    continue;
                }
                stays[k] = v, any = true;
                if (kept) kept->push_back(std::string(section) + " " + sel + "." + k + ": stays the code band (" + why + ")");
            }
            if (any) left[sel] = std::move(stays);
        }
        if (left.empty()) rest->erase(section);
        else (*rest)[section] = std::move(left);
    }
    if (add.empty()) {
        *rest = doc;
        return;
    }
    if (!store_locked_here()) registry_live_ensure_base();  // review of G4: before the lock (review4 NS1)
    std::lock_guard lock(store_mutex());
    Owner& o = g_owners[owner];
    o.mod = mod;
    land(owner, o);  // fix-gate-writes: its deferred writes first, in the order made
    auto edits = o.edits;
    for (const auto& [k, v] : add) edits[k] = v;
    std::string why;
    if (commit(owner, o, edits, &why) != Turn::Landed) {
        // the registry refused the turn: the whole document stays the code band, as before the Gate, said
        if (kept) kept->push_back("its values could not be registry edits (" + why + "): the document applies as Content code");
        *rest = doc;
        return;
    }
    *n = add.size();
}

void ready(KilnOwner owner) {
    if (store_locked_here()) return;  // a caller inside the lock: begin prepares it there, as before
    if (gate_owner(owner, nullptr)) registry_live_ensure_base();
}

void forget(KilnOwner owner) {
    std::lock_guard lock(store_mutex());
    const auto it = g_owners.find(owner);
    if (it == g_owners.end()) return;
    if (!it->second.waiting.empty()) --g_waiting;  // fix-gate-writes: its deferred writes go with it, never landed
    if (it->second.handle) {  // its registry edits come off with its layers (a revoked owner's change goes with it anyway)
        RegistryLiveReply r;
        registry_live_revert(owner, it->second.handle, &r);
    }
    g_owners.erase(it);
}

}  // namespace kc::codefront
