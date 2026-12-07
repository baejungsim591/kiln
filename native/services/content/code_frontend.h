// SPDX-License-Identifier: MIT
// kiln.content, the Gate (lane G4; DESIGN 3.2, owner decision D6): the old code APIs as front-ends for mods built for the Gate.
// A generation-1 mod's ContentEntry.Set / Content.Set, Content.Apply and block rules (BlockRuntime.AddRules -> apply_json) are its
// registry edits where a Kiln field maps the path one to one (registry_live_content_field): one retained live change per owner
// (kiln.registry.live begin/submit/commit, MANUAL), replaced whole in one turn at each write, so the owner's layer of each field
// is its last write, composed with every other writer by the registry's rules in its generation's band (above every older mod,
// in load order; each relative op on the value beneath). Revoking the owner takes the change out as any live change.
// What no Kiln field maps one to one (a raw member, a reference, a list, a converted field, an entry the registry does not hold)
// stays the old code band, as for a mod built before the Gate, and is named once per mod and path in kiln.log.
// A mod built before the Gate (generation 0) never comes here: its writes are the code band exactly as before.
// Threads: the tick thread, as the APIs it serves (registry_live enforces the world thread); takes the store's lock.
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "kiln_api.h"
#include "nlohmann/json.hpp"

namespace kc::codefront {

using ojson = nlohmann::ordered_json;

// fix-gate-writes: a mod writing many entries one at a time (ContentEntry.MaxStack = x per item) paid a whole registry turn per write
// over every edit it had made (O(n^2): 3,000 writes, 4.5 million edits composed). kiln.content's per-entry write defers instead: the
// owner's writes wait and land together, with its earlier edits, in one turn (flush), before anything can see them: the store's lock
// taken on that thread by anything but the owner's own next write (StoreMutex::lock calls settle first: every read, every other
// writer, Content.Apply, a pack, the registry's APIs, the next step's Pre) or the end of the step (kiln.content's Post); an unload
// (forget) drops them with the owner's edits. What the registry refuses at that turn ends in the code band as a refused write did
// (the caller's fallback, *why the registry's reason), so a write past the registry's edits-per-call cap, or one it refuses alone,
// lands as before; the last write of a field wins, and the owners' layers keep the order of their writes (another owner's write
// lands what waits first; owners waiting together land in the order of their last writes).
// fix-gamedata-gate-writes: kiln.gamedata's per-entry write (GameDataEntry.Set, set_json) defers the same way when its code band would
// write the value as one leaf (gamedata_api.cpp one_leaf), so its report is the same whichever way the turn goes.

// The owner's own writes on this thread while it lives (kiln.content's t_set, kiln.gamedata's t_set_json): its deferred writes keep
// waiting at the lock.
inline thread_local KilnOwner tl_burst = 0;
struct Burst {
    explicit Burst(KilnOwner owner) : prev_(tl_burst) { tl_burst = owner; }
    ~Burst() { tl_burst = prev_; }
    Burst(const Burst&) = delete;
    Burst& operator=(const Burst&) = delete;

private:
    KilnOwner prev_;
};
// What a deferred write ends as when the registry refuses it at the owner's turn: the old code band's write, with the reason (the
// store's lock held; the caller flushes the store once after).
using Fallback = std::function<void(const std::string& why)>;
// gate-writes-loops: the bytes a deferred write lands on in its entry (the Content field's offset and size there; a GameData leaf's
// from the entry's address, kiln.gamedata's items being kiln.content's; {0, 0}: any of the entry)
struct Spot {
    uint32_t offset = 0, bytes = 0;
};
// As set, deferred to the owner's next turn. false + *why: not a registry edit (no Kiln field is the path one to one); the caller
// writes the old code band now, as for set.
bool defer(KilnOwner owner, const std::string& mod, const std::string& registry, const std::string& entry, const std::string& path,
           const ojson& value, Spot spot, Fallback fallback, std::string* why);
// The owner's deferred writes land now, in one turn (0: every owner's). The world thread; any lock state.
void flush(KilnOwner owner = 0);
// The store's lock is about to be taken on a thread whose writes wait (StoreMutex::lock), or the step ends: every owner's but the
// one writing now (tl_burst) lands. Not under a Look.
void settle();

// gate-writes-loops: a loop that looks entries up or reads values between its writes (foreach over Content.Items, e.MaxStack =
// e.MaxStack * 10) paid a registry turn per write again: each read's lock landed what waited. A Content read (kiln.content's
// Count, EntryAt, Find, Get, Stacks; the drop-table hook) takes the store's lock under a Look, which lands nothing, then lands only
// what it can see (settle_read; why it sees nothing else: code_frontend.cpp, above settle_read). fix-gamedata-gate-writes: so does a
// GameData read (kiln.gamedata's Count, EntryAt, Find, Get, GetJson, Fields).
inline thread_local bool tl_look = false;
struct Look {
    Look() : prev_(tl_look) { tl_look = true; }
    ~Look() { tl_look = prev_; }
    Look(const Look&) = delete;
    Look& operator=(const Look&) = delete;

private:
    bool prev_;
};
// A Content or GameData read of one entry of registry ("items", "recipes", "loot"; kiln.gamedata's "perks", "arsenals", "buffs",
// "skills"; nullptr: a registry no write waits on) by its name, on the thread whose writes wait, the store's lock held or not: what waits lands first, all of it, when the read could
// see any of it (a write to the bytes [offset, offset + bytes) of that entry; bytes 0: to any of the entry, its MODIFIED flag
// and stacks), or anything of it could change another entry (a field another field's binding reads, an owner whose change is
// not the last one composed, more than one owner waiting). true: it landed (what the caller found may have changed).
bool settle_read(const char* registry, const std::string& entry, uint32_t offset = 0, uint32_t bytes = 0);

// The owner's mod is built for the Gate (*mod: its id). false: generation 0, or an owner bound to no mod (Kiln's own).
bool gate_owner(KilnOwner owner, std::string* mod);

// One value of a path of one entry of registry ("items", "recipes", "loot"), named by its Kiln id or debug name (the stage reads
// a debug name as game:<lower case>), as the owner's registry edit. value: a plain value or an op, as data packs write it (the
// game's enum names). false + *why: not a registry edit; the caller writes the old code band.
bool set(KilnOwner owner, const std::string& mod, const std::string& registry, const std::string& entry, const std::string& path,
         const ojson& value, std::string* why);
// Takes the owner's registry edit of that path off (it had one: true).
bool reset(KilnOwner owner, const std::string& registry, const std::string& entry, const std::string& path);

// A Kiln field of registry, named by Kiln, as the owner's registry edit (review of G4: GearStats' typed keys for a mod built for the
// Gate, items.power, items.armor.<kind> and items.socket: formulas or members Kiln reads another way, which no member path a mod
// writes is one to one). value: Kiln's value or op. false + *why: the registry refused it (nothing of it applies).
bool set_field(KilnOwner owner, const std::string& mod, const std::string& registry, const std::string& entry, const std::string& field,
               const ojson& value, std::string* why);
// Takes the owner's edits of these Kiln fields of that entry off; how many it had.
size_t reset_fields(KilnOwner owner, const std::string& registry, const std::string& entry, const std::vector<std::string>& fields);

// A pack document the owner's code applies (Content.Apply, block rules): every items / recipes / loot rule value a Kiln field
// maps one to one becomes the owner's registry edit (one turn for the document); *rest: the document without them, what the
// old code band applies; *edits: how many became edits; *kept: the values that stay, one line each.
void apply(KilnOwner owner, const std::string& mod, const ojson& doc, ojson* rest, size_t* edits, std::vector<std::string>* kept);

// Before kiln.content's or kiln.gamedata's entry point takes the store's lock: when the owner's mod is built for the Gate and the
// registry's base waits for a first use, it is prepared here, without the lock (review4 NS1). Nothing otherwise.
void ready(KilnOwner owner);

// The owner is gone (revoke_owner, an unload): its bookkeeping goes (the live change goes with the owner), and its writes that
// still wait with it.
void forget(KilnOwner owner);

}  // namespace kc::codefront
