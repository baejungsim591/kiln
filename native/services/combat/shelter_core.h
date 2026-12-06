// SPDX-License-Identifier: MIT
// kiln.combat's shelter (kiln.combat.shelter, native/core/abi/services/kiln_combat_shelter.h): the holds that make a player
// no one's target, the rule applyHitToEntity's hook applies to the hits on a sheltered player (the villager guard's civilian
// path, villager_guard.h, extended to players), and what the Pre scan clears in an enemy's aggro. Pure: host-tested by
// tests/shelter_test.cpp, no game. The game side is shelter.cpp.
//
//   - a hit on a sheltered player does not land when the creature behind it (the hit's root source, else its direct
//     source) is not a player, not the target itself, and has a Faction that is not on the players' side; heals land;
//     traps and hazards are no creatures (their factions Environment, HitAll and HitOthers, without an enemy's brain):
//     their hits land;
//   - an enemy (a creature with DynamicAggro that is not on the players' side) loses every aggro slot that names a
//     sheltered player, and its current target when that is one, unless a mod holds that target (the switch timer at
//     "never": a preference or a Gate pin). The decision is this file's; the bytes are kiln.world's frame ai.target
//     binder's (kiln.internal.world.aitarget), which re-reads them when the forget runs and shares one effect between the
//     holds (claims) on a player: Holds::snapshot gives them, Holds::take_ended the claims that ended since;
//   - a buff the game's applyBuff native would give a sheltered player is not applied when the creature behind it (the
//     applying impact's ImpactHierarchy root, else that impact itself) is one whose hit would not land: the same rule.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "factions.h"

namespace kc::shelter {

constexpr uint32_t kMaxPlayer = 1023;  // player entities are 1..1023 (16 on a dedicated server: slot + 1)
inline bool player_id(uint32_t e) { return e >= 1 && e <= kMaxPlayer; }
// keen::FactionType of the players' side (Player, AutomatedPlayer, PlayerAlly), and of traps, hazards and the
// environment, not of creatures (Environment, HitAll, HitOthers). Since 0.2.0-dev.32.16 the build's numbers by name
// (factions.h game_factions()). A source of a hazard faction is a creature only with an enemy's brain (DynamicAggro: the
// HitOthers plant spitters, the Environment fish). On a build without one of the names the shelter takes no hold
// (shelter.cpp), and the rules below drop nothing and clear no aggro.
inline bool factions_known() { return game_factions().players_known() && game_factions().hazards_known(); }
inline bool player_side(uint8_t f) { return game_factions().player_side(f); }
inline bool hazard_faction(uint8_t f) { return game_factions().hazard(f); }

constexpr uint64_t kScanEvery = 5;   // Pre runs between aggro scans (about 0.2 s on a server)
constexpr uint32_t kSlots = 6;       // DynamicAggro.targets: StaticArray<AggroTarget, 6>
constexpr int64_t kHeldTarget = INT64_MAX;  // kiln.creatures' target_prefer: DynamicAggro.nextAllowedTargetChangeTime "never"

// The sheltered players, a bit per player id: the hit hook (a worker thread) and kiln.npcai read it without a lock; Holds
// writes it under its mutex.
class Bits {
public:
    bool test(uint32_t e) const {
        return player_id(e) && (w_[e >> 6].load(std::memory_order_acquire) >> (e & 63)) & 1u;
    }
    uint32_t count() const { return n_.load(std::memory_order_acquire); }
    // ascending; returns how many there are, writes at most cap
    uint32_t list(uint32_t* out, uint32_t cap) const {
        uint32_t n = 0;
        for (uint32_t w = 0; w < kWords; ++w) {
            uint64_t bits = w_[w].load(std::memory_order_acquire);
            while (bits) {
                const uint32_t e = w * 64 + static_cast<uint32_t>(std::countr_zero(bits));
                bits &= bits - 1;
                if (out && n < cap) out[n] = e;
                ++n;
            }
        }
        return n;
    }

private:
    friend class Holds;
    static constexpr uint32_t kWords = (kMaxPlayer + 1) / 64;
    void set(uint32_t e, bool on) {
        const uint64_t m = 1ull << (e & 63);
        if (on) w_[e >> 6].fetch_or(m, std::memory_order_acq_rel);
        else w_[e >> 6].fetch_and(~m, std::memory_order_acq_rel);
        n_.fetch_add(on ? 1u : static_cast<uint32_t>(-1), std::memory_order_acq_rel);
    }
    std::array<std::atomic<uint64_t>, kWords> w_{};
    std::atomic<uint32_t> n_{0};
};

// The holds: one id per hold() call, any number per (owner, player); a player is sheltered while any hold on them is left.
// An id ends once: release of an ended id (by release_owner, the player leaving, the world stopping) changes nothing, so a
// stale handle never ends a newer hold. Any thread; a mutex (holds change a few times a second at most).
// Each hold is a claim of the forget effects the aggro scan asks for its player: snapshot() copies every sheltered player
// with its claims (hold id, owner), so several mods sheltering one player share one effect (no first owner); every hold
// that ends, on any thread and by any path, is queued as an ended claim, which the tick hands to the binder (take_ended):
// an ended hold writes nothing (it is not "target none").
class Holds {
public:
    static constexpr size_t kMax = 65536;  // KILN_SHELTER_MAX_HOLDS
    enum class Add { Ok, NotPlayer, Full, Retired };
    struct Claim {
        uint64_t hold = 0, owner = 0;
    };
    struct Sheltered {
        uint32_t player = 0;
        std::vector<Claim> claims;  // ascending hold id
    };

    // every sheltered player (ascending) and the holds on them, copied under the lock
    std::vector<Sheltered> snapshot() const {
        std::lock_guard l(mu_);
        std::vector<Sheltered> out;
        for (const auto& [id, h] : by_id_) {
            auto it = std::lower_bound(out.begin(), out.end(), h.player,
                                       [](const Sheltered& s, uint32_t p) { return s.player < p; });
            if (it == out.end() || it->player != h.player) it = out.insert(it, Sheltered{h.player, {}});
            auto at = std::lower_bound(it->claims.begin(), it->claims.end(), id,
                                       [](const Claim& c, uint64_t x) { return c.hold < x; });
            it->claims.insert(at, Claim{id, h.owner});
        }
        return out;
    }
    // the holds that ended since the last call, in the order they ended (any thread; the tick drains it)
    std::vector<uint64_t> take_ended() {
        std::lock_guard l(mu_);
        std::vector<uint64_t> out(ended_.begin(), ended_.end());
        ended_.clear();
        return out;
    }

    Add add(uint64_t owner, uint32_t player, uint64_t* id) {
        if (!player_id(player)) return Add::NotPlayer;
        std::lock_guard l(mu_);
        if (retired_.count(owner)) return Add::Retired;  // bugs-1206: checked under the lock retire_owner takes
        if (by_id_.size() >= kMax) return Add::Full;
        const uint64_t h = next_++;
        by_id_.emplace(h, Hold{owner, player});
        if (refs_[player]++ == 0) bits_.set(player, true);
        *id = h;
        return Add::Ok;
    }
    // true: the hold ended now
    bool release(uint64_t id) {
        std::lock_guard l(mu_);
        auto it = by_id_.find(id);
        if (it == by_id_.end()) return false;
        drop(it->first, it->second.player);
        by_id_.erase(it);
        return true;
    }
    // how many ended
    uint32_t release_owner(uint64_t owner) {
        return release_if([&](const Hold& h) { return h.owner == owner; });
    }
    // bugs-1206 (owner-retire-p1): the core revoked `owner`: its holds end and, in the same hold of the lock, its later
    // add answers Retired, so a hold racing the revoke is refused or ended, never kept. How many ended. Never waits.
    uint32_t retire_owner(uint64_t owner) {
        std::lock_guard l(mu_);
        retired_.insert(owner);
        return release_if_locked([&](const Hold& h) { return h.owner == owner; });
    }
    uint32_t release_player(uint32_t player) {
        return release_if([&](const Hold& h) { return h.player == player; });
    }
    uint32_t clear() {
        return release_if([](const Hold&) { return true; });
    }
    size_t holds() const {
        std::lock_guard l(mu_);
        return by_id_.size();
    }
    uint32_t refs(uint32_t player) const {
        std::lock_guard l(mu_);
        return player_id(player) ? refs_[player] : 0;
    }
    const Bits& bits() const { return bits_; }

private:
    struct Hold {
        uint64_t owner;
        uint32_t player;
    };
    void drop(uint64_t id, uint32_t player) {
        if (--refs_[player] == 0) bits_.set(player, false);
        if (ended_.size() >= kMax) ended_.pop_front();  // never more than there can be holds (the world's end clears them anyway)
        ended_.push_back(id);
    }
    template <class F>
    uint32_t release_if(F&& pick) {
        std::lock_guard l(mu_);
        return release_if_locked(pick);
    }
    template <class F>
    uint32_t release_if_locked(F&& pick) {  // mu_ held
        uint32_t n = 0;
        for (auto it = by_id_.begin(); it != by_id_.end();) {
            if (!pick(it->second)) {
                ++it;
                continue;
            }
            drop(it->first, it->second.player);
            it = by_id_.erase(it);
            ++n;
        }
        return n;
    }
    mutable std::mutex mu_;
    uint64_t next_ = 1;
    std::unordered_map<uint64_t, Hold> by_id_;
    std::array<uint32_t, kMaxPlayer + 1> refs_{};
    std::deque<uint64_t> ended_;  // claims that ended, not yet taken (mu_)
    std::unordered_set<uint64_t> retired_;  // revoked owners (mu_; owners are never reused)
    Bits bits_;
};

// What the hook knows about one entity hit (hold_filter.h hit_entities: target is the root target when the record has
// one, part what the hit landed on; attacker the root source, source the direct one).
struct HitFacts {
    uint32_t target = 0, part = 0, attacker = 0, source = 0;
    int32_t change = 0;          // the hit's health change: < 0 damage, > 0 a heal
    bool faction_known = false;  // the Faction of who() was read
    uint8_t faction = 0;
    bool brain = false;          // who() has DynamicAggro (an enemy's brain); read only for a hazard faction
};

// The creature behind the hit: its root source, else its direct source (0: none).
inline uint32_t who(const HitFacts& f) { return f.attacker ? f.attacker : f.source; }

// The sheltered player the hit is on (0: none).
inline uint32_t on_sheltered(const HitFacts& f, const Bits& b) {
    if (b.test(f.target)) return f.target;
    if (f.part != f.target && b.test(f.part)) return f.part;
    return 0;
}

// The hook reads who()'s Faction only for a hit this can still drop: a damage (or zero) hit on a sheltered player by
// someone who is not a player and not the target.
inline bool needs_faction(const HitFacts& f, const Bits& b) {
    if (f.change > 0 || !b.count()) return false;
    const uint32_t s = on_sheltered(f, b);
    const uint32_t w = who(f);
    return s && w && w != s && !player_id(w);
}

// The hook reads whether who() has an enemy's brain only when its Faction is a trap's or the environment's.
inline bool needs_brain(const HitFacts& f, const Bits& b) {
    return needs_faction(f, b) && f.faction_known && hazard_faction(f.faction);
}

// The rule for one hit: true = it does not land (no health or stamina change, no reaction, no HitEvent). A creature not on
// the players' side: a creature faction, or a trap's or the environment's faction with an enemy's brain.
inline bool drops(const HitFacts& f, const Bits& b) {
    if (!factions_known() || !needs_faction(f, b) || !f.faction_known || player_side(f.faction)) return false;
    return !hazard_faction(f.faction) || f.brain;
}

// ---- buffs: the game's applyBuff native (kiln.abilities' Before attachment; sigdb combat-shelter.json) ----
// applyBuff(buffType, target, damage, item, lifetime) (server 0x17cb50, client 0x3db990): an argument is 0 when not
// connected, else a handle whose low 16 bits index the program's ImpactVariable layout (24 bytes each, the u16 offset
// at +0x0e into the instance's data). The native answers error 0x18 when the buff or the target is not connected, value 0
// for target 0, else calls applyBuffCore(target, source = the iterator's entity, ...) and answers value 1 when it applied
// and 0 when it did not. Kiln's "not applied" is that last answer: error 0, value 0.
struct BuffCall {
    const uint32_t* args = nullptr;
    uint32_t argc = 0;
    const uint8_t* layout = nullptr;  // ImpactVariable[layout_count]
    uint64_t layout_count = 0;
    const uint8_t* data = nullptr;    // the instance's variables
    uint64_t data_size = 0;
};
constexpr uint32_t kBuffArgTarget = 1;   // args[1] (sigdb combat/shelter.target_arg: its byte offset 4)
constexpr uint32_t kVarStride = 24, kVarOffset = 0x0e;  // ImpactVariable size, its u16 offsetInBytes (combat/shelter.var_offset)

// The buff's target as the native reads it. false: not connected, or a variable outside the layout or the instance's
// data (the game's native then answers as it does).
inline bool buff_target(const BuffCall& c, uint32_t* out) {
    if (!c.args || c.argc <= kBuffArgTarget || !c.layout || !c.data) return false;
    const uint32_t h = c.args[kBuffArgTarget];
    if (!h) return false;
    const uint32_t idx = h & 0xFFFFu;  // the native's movzx of the low word
    if (idx >= c.layout_count) return false;
    uint16_t off = 0;
    std::memcpy(&off, c.layout + static_cast<size_t>(idx) * kVarStride + kVarOffset, 2);
    if (static_cast<uint64_t>(off) + 4 > c.data_size) return false;
    std::memcpy(out, c.data + off, 4);
    return true;
}

// What the attachment learned about one applyBuff call on a sheltered player (for the log and the tests).
struct BuffSeen {
    uint32_t target = 0, source = 0, root = 0;
    uint32_t judged = 0;  // whose Faction decided (the root, else the source; the source when the root's did not read)
    HitFacts facts;
};

// One applyBuff call: true = the buff is not applied. The same rule as a hit (drops()): the buff's target is a sheltered
// player, and the creature behind it is not a player, not the target, not on the players' side, and not a trap or a
// hazard (Environment, HitAll, HitOthers without an enemy's DynamicAggro). The creature behind it is the applying
// impact's ImpactHierarchy root (applyBuffCore gives the buff entity that root: an enemy's attack, its projectile, its
// explosion and the pool it leaves all have the enemy as root), else the impact itself; when the root's Faction does not
// read (an enemy gone while its pool lingers), the impact's own Faction decides. Nothing is read for a call whose target is
// not a sheltered player. G: uint32_t source() (the iterator's entity, the source the game passes on), uint32_t root(e)
// (0: none), bool faction(e, uint8_t*), bool brain(e) (has DynamicAggro).
template <class G>
inline bool buff_drops(const BuffCall& c, const Bits& b, G& g, BuffSeen* seen = nullptr) {
    if (!b.count()) return false;
    uint32_t target = 0;
    if (!buff_target(c, &target) || !b.test(target)) return false;
    const uint32_t source = g.source();
    const uint32_t root = source ? g.root(source) : 0;
    HitFacts f;
    f.target = f.part = target, f.attacker = root, f.source = source, f.change = 0;
    if (!needs_faction(f, b)) return false;  // no creature behind it, a player's, or the target's own
    uint32_t judged = who(f);
    f.faction_known = g.faction(judged, &f.faction);
    if (!f.faction_known && judged != source && source && source != target && !player_id(source)) {
        judged = source;
        f.faction_known = g.faction(judged, &f.faction);
    }
    if (needs_brain(f, b)) f.brain = g.brain(judged);
    if (seen) *seen = BuffSeen{target, source, root, judged, f};
    return drops(f, b);
}

// Why buffs are not dropped here ("" when they are). feature: sigdb combat.shelter.buffs; layout: its captured constants
// are the ones the attachment reads by (target args[1], ImpactVariable offset +0x0e, data at NativeCtx+0x10, the iterator
// at NativeCtx+0x30, value 1 = applied); attach: kiln.abilities with native attachments whose natives hook is in
// (native_counters' NATIVES flag; without it every native_attach answers UNAVAILABLE); types: the reflected
// ImpactHierarchy.rootImpactId.
inline std::string buffs_why(bool feature, bool layout, bool attach, bool types) {
    if (!feature) return "sigdb feature combat.shelter.buffs did not resolve on this build";
    if (!layout) return "the game's applyBuff reads its arguments differently on this build (sigdb combat/shelter constants)";
    if (!attach) return "kiln.abilities has no native attachments here (older than 0.2.0-dev.29, or its natives are off on this build)";
    if (!types) return "the reflected ImpactHierarchy.rootImpactId was not found on this build";
    return "";
}

// One enemy's aggro as the Pre scan reads it.
struct AggroView {
    bool faction_known = false;
    uint8_t faction = 0;              // the creature's own Faction
    uint32_t slots[kSlots] = {};      // DynamicAggro.targets[i].entityId (0: a free slot)
    uint32_t target = 0;              // SelectedTargets.targets[0].targetEntityId
    int64_t next_change = 0;          // DynamicAggro.nextAllowedTargetChangeTime
};
struct AggroPlan {
    uint8_t clear = 0;         // bit i: zero slot i
    bool drop_target = false;  // let go of the current target
    bool kept = false;         // the current target is sheltered and a mod holds it: kept
    bool any() const { return clear || drop_target; }
};

// Any of the enemy's slots or its current target names a sheltered player (the scan reads the Faction only then; plan()
// does nothing for an enemy without one).
inline bool names_sheltered(const AggroView& v, const Bits& b) {
    if (!b.count()) return false;
    for (uint32_t i = 0; i < kSlots; ++i)
        if (b.test(v.slots[i])) return true;
    return b.test(v.target);
}

inline AggroPlan plan(const AggroView& v, const Bits& b) {
    AggroPlan p;
    if (!b.count() || !factions_known() || !v.faction_known || player_side(v.faction)) return p;  // pets, allies, villagers: not enemies
    for (uint32_t i = 0; i < kSlots; ++i)
        if (b.test(v.slots[i])) p.clear |= static_cast<uint8_t>(1u << i);
    if (b.test(v.target)) {
        if (v.next_change == kHeldTarget) p.kept = true;
        else p.drop_target = true;
    }
    return p;
}

// Why aggro does not work here ("" when it does). layout: the reflected DynamicAggro / SelectedTargets fields were found;
// npcai: kiln.npcai's table is here; npcai_failed: its faction hooks failed to go in (its status' install-failed mark);
// binder: why kiln.world's frame ai.target binder cannot apply a forget ("" when it can: it does every write).
inline std::string aggro_why(bool layout, bool npcai, bool npcai_failed, const std::string& binder = "") {
    if (!npcai) return "kiln.npcai is not loaded (its faction functions are not found on this build, or no kiln-npcai.dll)";
    if (npcai_failed) return "kiln.npcai's faction hooks did not go in (kiln.log: npcai)";
    if (!layout) return "the reflected layout of DynamicAggro or SelectedTargets was not found on this build";
    if (!binder.empty()) return "kiln.world's ai.target binder cannot clear an enemy's aggro: " + binder;
    return "";
}

// The capability row's text. aggro: -1 not decided yet (no server world so far), 0 off (why), 1 on. buffs_off: why
// enemies' buffs still land ("" when they don't).
inline std::string row_text(bool hits, int aggro, const std::string& why, const std::string& buffs_off = "",
                            const std::string& off = "") {
    if (!hits) return off.empty() ? "the shelter needs the hit hook: combat.hits did not resolve on this build" : "the shelter is off: " + off;
    std::string t = "hits: true; aggro: ";
    if (aggro > 0) t += "true";
    else if (aggro < 0) t += "decided once a server world runs";
    else t += "false (" + why + ")";
    t += buffs_off.empty() ? "; buffs: true" : "; buffs: false (" + buffs_off + ")";
    return t;
}

}  // namespace kc::shelter
