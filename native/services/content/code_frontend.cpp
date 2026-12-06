// SPDX-License-Identifier: MIT
// kiln.content, the Gate (lane G4): the old code APIs as front-ends for mods built for the Gate (code_frontend.h).
#include "code_frontend.h"

#include <algorithm>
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

struct Owner {
    std::string mod;
    uint64_t handle = 0;  // its retained MANUAL live change
    std::map<std::tuple<std::string, std::string, std::string>, json> edits;  // (registry, entry, field) -> op
};
std::map<KilnOwner, Owner> g_owners;  // under store_mutex

// The owner's edits as one IR document, committed in one turn in place of its earlier change (registry_live_replace), so its
// layer of each field is the last write. false + *why: the registry refused it (nothing of it applies; the earlier change stays).
bool commit(KilnOwner owner, Owner& o, const std::map<std::tuple<std::string, std::string, std::string>, json>& edits, std::string* why) {
    if (edits.empty()) {
        if (o.handle) {
            RegistryLiveReply r;
            registry_live_revert(owner, o.handle, &r);
            o.handle = 0;
        }
        o.edits.clear();
        return true;
    }
    json list = json::array();
    for (const auto& [where, op] : edits)
        list.push_back({{"registry", std::get<0>(where)}, {"select", {{"id", std::get<1>(where)}}}, {"field", std::get<2>(where)}, {"op", op}});
    const std::string ir = json{{"ir", 1}, {"mod", o.mod}, {"stage", "alter"}, {"source", "code: " + owner_label(owner)}, {"edits", list}}.dump();
    uint64_t h = 0;
    RegistryLiveReply reply;
    if (const KilnResult rc = registry_live_begin(owner, o.mod, KILN_REGISTRY_LIVE_MANUAL, &h); rc != KILN_OK)
        return *why = "the registry takes no change now (" + std::to_string(rc) + ")", false;
    std::string report;
    if (registry_live_submit(owner, h, ir, &reply, &report) != KILN_OK || reply.refused || !reply.accepted) {
        RegistryLiveReply ignored;
        registry_live_revert(owner, h, &ignored);
        const auto r = json::parse(report, nullptr, false);
        *why = "the registry refused it";
        if (r.is_object() && r.contains("refused") && r["refused"].is_array() && !r["refused"].empty() && r["refused"][0].contains("reason"))
            *why = r["refused"][0]["reason"].get<std::string>();
        return false;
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
    if (rc != KILN_OK || (reply.outcome != RegistryLiveOutcome::Applied && reply.outcome != RegistryLiveOutcome::PendingWorld))
        return *why = reply.reason.empty() ? "the registry did not apply it (" + std::to_string(rc) + ")" : reply.reason, false;
    o.handle = h;
    o.edits = edits;
    return true;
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
    auto edits = o.edits;
    edits[{registry, entry, field}] = kiln;
    return commit(owner, o, edits, why);
}

bool defer(KilnOwner owner, const std::string& mod, const std::string& registry, const std::string& entry, const std::string& path,
           const ojson& value, Fallback fallback, std::string* why) {
    std::string field;
    json kiln;
    if (!registry_live_content_field(registry, path, json::parse(value.dump()), &field, &kiln, why)) return false;
    if (!set(owner, mod, registry, entry, path, value, why) && fallback) fallback(*why);
    return true;
}
void flush(KilnOwner) {}
void settle() {}

bool reset(KilnOwner owner, const std::string& registry, const std::string& entry, const std::string& path) {
    std::string field, why;
    json kiln;
    if (!registry_live_content_field(registry, path, json(), &field, &kiln, &why)) return false;
    std::lock_guard lock(store_mutex());
    const auto it = g_owners.find(owner);
    if (it == g_owners.end()) return false;
    auto edits = it->second.edits;
    if (!edits.erase({registry, entry, field})) return false;
    return commit(owner, it->second, edits, &why);
}

bool set_field(KilnOwner owner, const std::string& mod, const std::string& registry, const std::string& entry, const std::string& field,
               const ojson& value, std::string* why) {
    if (!store_locked_here()) registry_live_ensure_base();  // before the lock (review4 NS1)
    std::lock_guard lock(store_mutex());
    Owner& o = g_owners[owner];
    o.mod = mod;
    auto edits = o.edits;
    edits[{registry, entry, field}] = json::parse(value.dump());
    return commit(owner, o, edits, why);
}

size_t reset_fields(KilnOwner owner, const std::string& registry, const std::string& entry, const std::vector<std::string>& fields) {
    std::lock_guard lock(store_mutex());
    const auto it = g_owners.find(owner);
    if (it == g_owners.end()) return 0;
    auto edits = it->second.edits;
    size_t n = 0;
    for (const std::string& f : fields) n += edits.erase({registry, entry, f});
    std::string why;
    if (!n || !commit(owner, it->second, edits, &why)) return 0;
    return n;
}

void apply(KilnOwner owner, const std::string& mod, const ojson& doc, ojson* rest, size_t* n, std::vector<std::string>* kept) {
    *rest = doc;
    *n = 0;
    if (!doc.is_object()) return;
    std::map<std::tuple<std::string, std::string, std::string>, json> add;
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
    auto edits = o.edits;
    for (const auto& [k, v] : add) edits[k] = v;
    std::string why;
    if (!commit(owner, o, edits, &why)) {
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
    if (it->second.handle) {  // its registry edits come off with its layers (a revoked owner's change goes with it anyway)
        RegistryLiveReply r;
        registry_live_revert(owner, it->second.handle, &r);
    }
    g_owners.erase(it);
}

}  // namespace kc::codefront
