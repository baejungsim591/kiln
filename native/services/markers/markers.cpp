// SPDX-License-Identifier: MIT
// kiln.markers (services/kiln_markers.h): session-only markers on the game's map, Kiln's compass strip and world labels,
// and the internal kiln.markers.bridge the managed built-in receiver uses. Dossier chapter 04; docs/kiln/services/markers.md.
//
// This file is the glue to the core (glue.h): it publishes both tables and the capability rows, feeds the store (store.h)
// and the parts (anchors, surfaces, link) the world lifecycle and each world's Post, and delivers the queued notifications
// at each step (and on the stopping thread when a world stops).
//
// The Gate (lane G15; DESIGN 2.6, owner decision 12): kiln.markers is the binder of three kinds (client_gate.h):
//  - localMarkers (client-owned, the client world): the local store's records as a view, remove and clear as actions for
//    Kiln.Gate under the calling mod's owner at the client turn (set stays Kiln.Markers': a spec is more than a JSON line);
//  - playerMarkers (server-owned, keyed by the recipient; e:0 is the broadcast layer): what the server sends one player;
//    unsend, clear and suppress as actions under the calling mod's owner at the server turn (send stays Kiln.Markers');
//  - personalPins (client-owned, the client world; EMBER #15 step 4, pins_gate.h): the player's own map pins through
//    kiln.pins' table: count as a view, remove queued under the calling mod's owner (create stays Kiln.Markers' Pins).
// The table keeps its immediate behaviour and records each call with the Gate under its caller, on the kind of its layer.
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include "kiln_api.h"
#include "services/kiln_assets.h"
#include "services/kiln_caps.h"
#include "services/kiln_markers.h"

#include "../../core/src/gate_schema.g.h"
#include "../../core/src/services/client_gate.h"
#include "arena.h"
#include "catalog.h"
#include "events.h"
#include "glue.h"
#include "map_hits.h"
#include "pins_gate.h"
#include "pins_watch.h"
#include "store.h"
#include "../owner_retire.h"

namespace {
const KilnCapsApi* g_caps = nullptr;
void log_line(int level, const char* text);
kmk::Arena g_arena;
kmk::Switches g_switches;
kmk::Store g_store(g_arena, g_switches);
kmk::Subscribers g_subs(&log_line);
kmk::CatalogHolder g_catalog;
}  // namespace

namespace kmk {

Glue g;

void logf(int32_t level, const char* fmt, ...) {
    if (!g.api) return;
    char text[768];
    va_list v;
    va_start(v, fmt);
    const int n = std::vsnprintf(text, sizeof text, fmt, v);
    va_end(v);
    if (n > 0) g.api->log(g.owner, level, KilnStr{text, static_cast<size_t>(n < static_cast<int>(sizeof text) ? n : static_cast<int>(sizeof text) - 1)});
}

void report(const char* name, uint32_t state, uint32_t reason, const char* text) {
    if (!g_caps || !g_caps->report) return;
    g_caps->report(g.owner, KilnStr{name, std::strlen(name)}, state, reason, KilnStr{text, std::strlen(text)});
}

}  // namespace kmk

namespace {

using kmk::g;
using kmk::logf;
using kmk::report;

#define KM_STR(s) KilnStr{s, sizeof(s) - 1}

void log_line(int level, const char* text) {
    if (g.api) g.api->log(g.owner, level, KilnStr{text, std::strlen(text)});
}

const KilnAssetsApi* g_assets = nullptr;
bool g_client_pre = false;
bool g_client_post = false;  // the client world's Post is ours
bool g_server_post = false;  // the server world's Post is ours

// ---- capability rows (chapter 04 §5) ------------------------------------------------------------------------------------

constexpr char kLocal[] = "markers.local";
constexpr char kCatalog[] = "markers.catalog";
constexpr char kMapText[] = "markers.map_text";
constexpr char kMapColor[] = "markers.map_color";

// markers.catalog: a client reads the game's resources through kiln.assets; a dedicated server has none and takes the
// catalog from a verified client over the marker link (not built yet).
std::atomic<bool> g_catalog_reader{false};
const char* g_catalog_off = "";
uint32_t g_catalog_off_reason = KILN_CAP_REASON_POLICY;

// The rows of the glue; each part reports its own (anchors_ready, surfaces_ready, link_ready).
void report_rows() {
    if (g_catalog_reader)
        report(kCatalog, KILN_CAP_AVAILABLE, KILN_CAP_REASON_NONE, "");
    else
        report(kCatalog, KILN_CAP_UNAVAILABLE, g_catalog_off_reason, g_catalog_off);
    // markers.map_text (issue 160): a client's row is the surfaces' (it needs markers.map and markers.map_tooltip_text)
    if (g.side != KILN_SIDE_CLIENT)
        report(kMapText, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_WRONG_SIDE,
               "the native map tooltip is a game client's; a server sends NativeTooltip markers (markers.send) and each "
               "player's Kiln shows the text where its client can (that player's markers.map_text)");
    // markers.map_color (issue 162): the same; a server's Rgba goes out as before, each player's Kiln picks the pin colour
    if (g.side != KILN_SIDE_CLIENT)
        report(kMapColor, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_WRONG_SIDE,
               "map pin colours are a game client's; a server sends markers with their Rgba (markers.send) and each "
               "player's Kiln colours the pin where its client can (that player's markers.map_color)");
    if (g.side != KILN_SIDE_CLIENT)
        report(kLocal, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_WRONG_SIDE, "local markers are a game client's; a server sends them (markers.send)");
    else if (!g.lifecycle)
        report(kLocal, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_SYMBOL_MISSING, "needs world.lifecycle (a client's markers end with its world)");
    else if (!g_client_post)
        report(kLocal, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, "the client world's step could not be subscribed");
    else
        report(kLocal, KILN_CAP_AVAILABLE, KILN_CAP_REASON_NONE, "");
}

// ---- results ----------------------------------------------------------------------------------------------------------

bool result_ok(const KilnMarkerResult* r) { return r && r->size >= sizeof(KilnMarkerResult); }

void clear_result(KilnMarkerResult* r) {
    const uint32_t size = r->size;
    std::memset(r, 0, sizeof(KilnMarkerResult));
    r->size = size;
}


// KILN_ERR_UNAVAILABLE with the row's name as the reason (header: "Results")
KilnResult off(KilnMarkerResult* r, const char* capability) {
    if (result_ok(r)) {
        clear_result(r);
        std::snprintf(r->reason, sizeof r->reason, "%s", capability);
    }
    return KILN_ERR_UNAVAILABLE;
}

// ---- delivery -----------------------------------------------------------------------------------------------------------

// The role's queued notes, then `extra` (the surfaces' visibility notes), as one batch.
void dispatch(uint32_t role, std::vector<kmk::Note>* extra = nullptr) {
    g_subs.dispatch([role, extra] {
        auto batch = g_store.take(role);
        if (extra) batch.insert(batch.end(), extra->begin(), extra->end());
        return batch;
    });
}

void KILN_CALL on_world(const KilnWorldEvent* e, void*) {
    if (!e || (e->kind != KILN_WORLD_SERVER && e->kind != KILN_WORLD_CLIENT)) return;
    const uint32_t role = e->kind == KILN_WORLD_CLIENT ? kmk::kRoleClient : kmk::kRoleServer;
    kmk::pins_world(*e);
    if (e->event == KILN_WORLD_STARTED) {
        g_store.world_started(e->kind);
        kmk::anchors_world(*e);
        kmk::link_world(*e);
    } else if (e->event == KILN_WORLD_STOPPING) {
        // anchors end first (their storage can be reused), then the link and the surfaces; records end with their world and
        // their last notes go out before the stop returns, on this (stopping) thread
        kmk::anchors_world(*e);
        kmk::link_world(*e);
        std::vector<kmk::Note> notes;
        kmk::surfaces_world(*e, &notes);
        g_store.world_stopping(e->kind);
        dispatch(role, &notes);
    }
}

// ---- the icon catalog (client) ------------------------------------------------------------------------------------------

bool read_asset(const uint8_t guid[16], uint32_t type, size_t limit, std::vector<uint8_t>* out, void*) {
    KilnAssetKey key{};
    std::memcpy(key.guid, guid, 16);
    key.type = type;
    key.part = 0;
    size_t len = 0;
    KilnResult rc = g_assets->resource_read(&key, nullptr, 0, &len);
    if (rc != KILN_ERR_BUFFER_TOO_SMALL && rc != KILN_OK) return false;
    if (len > limit) return false;
    out->resize(len);
    if (!len) return true;
    rc = g_assets->resource_read(&key, out->data(), out->size(), &len);
    return rc == KILN_OK && len == out->size();
}

void post_catalog(uint32_t ready, uint32_t count, uint64_t generation, const std::string& reason) {
    KilnMarkerCatalogChange c{};
    c.size = sizeof c;
    c.ready = ready;
    c.count = count;
    c.generation = generation;
    std::snprintf(c.reason, sizeof c.reason, "%s", reason.c_str());
    g_store.post_catalog(kmk::kRoleClient, c);
}

// when_resources_ready: on the game's thread, once its resource service is up (before the game read anything).
void KILN_CALL on_resources_ready(void*) {
    kmk::pins_types(&read_asset, nullptr);
    std::string why;
    auto c = kmk::read_catalog(&read_asset, nullptr, &why);
    if (!c) {
        logf(KILN_LOG_WARN, "markers: the icon catalog could not be read: %s; markers.catalog is off", why.c_str());
        g_catalog_reader = false;
        g_catalog_off_reason = KILN_CAP_REASON_FAULTED;
        report(kCatalog, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, ("the game's marker types could not be read: " + why).c_str());
        post_catalog(0, 0, 0, why);
        return;
    }
    // this client's build record pairs it with its verified catalog (kMapPairQualified, catalog.h)
    const std::string digest = c->digest_hex();
    const bool paired = g.api->feature && g.api->feature(KM_STR(kmk::kMapPairQualified));
    const bool verified = paired && kmk::map_pair_qualified(g.exe, digest);
    std::string reason;
    if (!verified)
        reason = paired ? "native map icons stay off: the game's marker types differ from the verified catalog of this build"
                        : "native map icons stay off: no verified catalog for this game build (its build record pairs none: a game update needs a markers.map_pair record entry)";
    const uint32_t count = static_cast<uint32_t>(c->rows.size()), map = c->map_rows();
    g_catalog.publish(std::move(c), verified, reason);
    logf(KILN_LOG_INFO, "markers: icon catalog: %u marker types with an icon, %u for the map, sha256 %s (%s)", count, map, digest.c_str(),
         verified ? "the verified pair of this build" : reason.c_str());
    post_catalog(1, count, g_catalog.generation(), reason);
}

// Once a second the client's marker metadata is read again: when it differs from the published catalog (another mod
// replaced the registry, a hot reload), native map icons stay off until the game restarts (chapter 04 §4.3).
std::chrono::steady_clock::time_point g_next_check{};

void recheck_catalog() {
    const auto now = std::chrono::steady_clock::now();
    if (now < g_next_check) return;
    g_next_check = now + std::chrono::seconds(1);
    if (g_assets) kmk::pins_types(&read_asset, nullptr);
    const auto c = g_catalog.get();
    if (!c || g_catalog.changed()) return;
    std::string why;
    const auto fresh = kmk::read_catalog(&read_asset, nullptr, &why);
    if (fresh && fresh->digest == c->digest) return;
    const std::string reason = fresh ? "native map icons are off until the game restarts: the game's marker types changed (sha256 " + fresh->digest_hex() + ")"
                                     : "native map icons are off until the game restarts: the game's marker types can no longer be read (" + why + ")";
    g_catalog.latch_changed(reason);
    logf(KILN_LOG_WARN, "markers: %s", reason.c_str());
}

void KILN_CALL on_client_pre(const KilnTickInfo*, void*) { kmk::pins_pre(); }

void KILN_CALL on_client_post(const KilnTickInfo*, void*) {
    kmk::surfaces_apply_deletes();  // the player's map Removes of Kiln rows since the last Post (issue 163)
    kmk::pins_post();  // sampled reads and the queued pin events after the game's update
    recheck_catalog();
    kmk::anchors_post(KILN_WORLD_CLIENT);
    kmk::link_client_post();
    std::vector<kmk::Note> notes;
    kmk::surfaces_client_post(&notes);
    dispatch(kmk::kRoleClient, &notes);
}

void KILN_CALL on_server_post(const KilnTickInfo*, void*) {
    kmk::anchors_post(KILN_WORLD_SERVER);
    kmk::link_server_post();
    dispatch(kmk::kRoleServer);
}

// ---- kiln.markers v1 ----------------------------------------------------------------------------------------------------

KilnResult KILN_CALL t_bind_owner(KilnOwner owner, KilnStr ns) { return g_store.bind(owner, ns); }
KilnResult KILN_CALL t_release_owner(KilnOwner owner) {
    if (!owner) return KILN_ERR_INVALID_ARGUMENT;
    g_subs.remove_owner(owner);  // its callbacks first: what follows is for the others
    kmk::link_release_owner(owner);
    const KilnResult rc = g_store.release(owner);
    kmk::anchors_release_owner(owner);  // after the store dropped the records' references
    return rc;
}
// bugs-1206 (services/owner_retire.h, owner-retire-p1): the core revoked `owner`. On the revoking thread, never waiting
// (a callback of the owner running on another thread may itself wait for this thread): its subscriptions take no new
// call and leave the list, and its later subscribe answers KILN_ERR_REVOKED (the list's lock); its sent records, local
// markers, namespace and anchor leases go as on release_owner, and its later bind_owner answers KILN_ERR_REVOKED (the
// store's lock). Nothing is left to drain: release_owner, if Kiln.Markers calls it too, still waits for a running
// callback. Its pins and surfaces observe the owner themselves.
void KILN_CALL owner_retiring(KilnOwner owner, void*) {
    kiln::retire::mark(owner);
    g_subs.close_owner(owner);  // its callbacks first: what follows is for the others
    kmk::link_release_owner(owner);
    g_store.retire(owner);
    kmk::anchors_release_owner(owner);  // after the store dropped the records' references
}
KilnResult KILN_CALL t_catalog_count(uint32_t* count, uint64_t* generation) {
    if (!count || !generation) return KILN_ERR_INVALID_ARGUMENT;
    *count = 0;
    *generation = 0;
    if (!g_catalog_reader) return KILN_ERR_UNAVAILABLE;
    if (const auto c = g_catalog.get()) {
        *count = static_cast<uint32_t>(c->rows.size());
        *generation = g_catalog.generation();
    }
    return KILN_OK;
}
KilnResult KILN_CALL t_catalog_at(uint32_t index, KilnMarkerIcon* out) {
    if (!out || out->size < sizeof(KilnMarkerIcon)) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_catalog_reader) return KILN_ERR_UNAVAILABLE;
    const auto c = g_catalog.get();
    if (!c || index >= c->rows.size()) return KILN_ERR_NOT_FOUND;
    kmk::fill_icon(c->rows[index], out);
    return KILN_OK;
}
KilnResult KILN_CALL t_catalog_resolve(KilnStr name, KilnMarkerIcon* out, KilnMarkerResult* r) {
    if (!result_ok(r) || !out || out->size < sizeof(KilnMarkerIcon)) return KILN_ERR_INVALID_ARGUMENT;
    clear_result(r);
    if (!g_catalog_reader) return off(r, kCatalog);
    if (!name.ptr && name.len) return KILN_ERR_INVALID_ARGUMENT;
    const std::string_view n = name.len ? std::string_view(name.ptr, name.len) : std::string_view();
    const auto c = g_catalog.get();
    const kmk::IconRow* row = nullptr;
    uint32_t matches = 0;
    if (!c) {
        // the syntax is checked first, also while warming up
        kmk::Catalog empty;
        if (kmk::resolve(empty, n, &row, &matches) == kmk::Resolved::BadSyntax) {
            std::snprintf(r->reason, sizeof r->reason, "an icon name is 1 to 128 printable ASCII characters: a canonical key (type: and eight hex digits) or an alias");
            return KILN_ERR_INVALID_ARGUMENT;
        }
        r->status = KILN_MARKER_CATALOG_NOT_READY;
        std::snprintf(r->reason, sizeof r->reason, "CatalogNotReady: the icon catalog is still warming up");
        return KILN_OK;
    }
    switch (kmk::resolve(*c, n, &row, &matches)) {
        case kmk::Resolved::Ok:
            kmk::fill_icon(*row, out);
            r->status = KILN_MARKER_ACCEPTED;
            return KILN_OK;
        case kmk::Resolved::NotFound:
            r->status = KILN_MARKER_NOT_FOUND;
            std::snprintf(r->reason, sizeof r->reason, "NotFound: no icon named '%.*s'", static_cast<int>(n.size()), n.data());
            return KILN_OK;
        case kmk::Resolved::Ambiguous:
            r->status = KILN_MARKER_AMBIGUOUS;
            std::snprintf(r->reason, sizeof r->reason, "Ambiguous: '%.*s' is the alias of %u icons; use a canonical key (type:...)",
                          static_cast<int>(n.size()), n.data(), matches);
            return KILN_OK;
        case kmk::Resolved::BadSyntax: break;
    }
    std::snprintf(r->reason, sizeof r->reason, "an icon name is 1 to 128 printable ASCII characters: a canonical key (type: and eight hex digits) or an alias");
    return KILN_ERR_INVALID_ARGUMENT;
}
KilnResult KILN_CALL t_world_epoch(uint32_t kind, uint64_t* epoch) { return g_store.world_epoch(kind, epoch); }
KilnResult KILN_CALL t_capture_anchor(KilnOwner owner, uint32_t kind, uint64_t epoch, KilnEntity entity, KilnMarkerAnchorResult* out) {
    return kmk::anchors_capture(owner, kind, epoch, entity, out);
}
KilnResult KILN_CALL t_release_anchor(KilnOwner owner, KilnMarkerAnchor anchor) { return kmk::anchors_release(owner, anchor); }
// ---- the Gate's kinds ----
namespace cg = kiln::clientgate;
namespace gs = kiln::gate::schema;

std::mutex g_sent_mu;  // a leaf
std::unordered_map<KilnEntity, uint32_t> g_sent;  // accepted sends per recipient this session (bounded by the players)

KilnResult KILN_CALL local_read(void*, uint32_t field, const KilnGateKey&, KilnContentValue* out) {
    if (field != 0) return KILN_ERR_INVALID_ARGUMENT;
    *out = cg::vint(g_store.local_count());  // count
    return KILN_OK;
}
KilnResult KILN_CALL player_read(void*, uint32_t field, const KilnGateKey& key, KilnContentValue* out) {
    if (field != 0) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard l(g_sent_mu);
    auto it = g_sent.find(static_cast<KilnEntity>(key.a));
    *out = cg::vint(it == g_sent.end() ? 0 : it->second);  // sent
    return KILN_OK;
}
cg::Kind& local_kind() {
    static cg::Kind k = [] {
        cg::Callbacks cb;
        cb.read = &local_read;
        return cg::Kind(gs::kLocalMarkersRegistry, gs::kLocalMarkersFields, gs::kLocalMarkersFieldCount, gs::kLocalMarkersActions,
                        gs::kLocalMarkersActionCount, gs::kLocalMarkersKey, KILN_WORLD_CLIENT, gs::kLocalMarkersSide, cb,
                        KILN_GATE_KIND_NO_SAVE | KILN_GATE_KIND_READ_ANY_THREAD);
    }();
    return k;
}
cg::Kind& player_kind() {
    static cg::Kind k = [] {
        cg::Callbacks cb;
        cb.read = &player_read;
        return cg::Kind(gs::kPlayerMarkersRegistry, gs::kPlayerMarkersFields, gs::kPlayerMarkersFieldCount, gs::kPlayerMarkersActions,
                        gs::kPlayerMarkersActionCount, gs::kPlayerMarkersKey, KILN_WORLD_SERVER, gs::kPlayerMarkersSide, cb,
                        KILN_GATE_KIND_NO_SAVE | KILN_GATE_KIND_READ_ANY_THREAD);
    }();
    return k;
}
// personalPins: the player's own map pins, answered through kiln.pins' own table (pins_gate.h)
kmk::pins::GateKind& pins_kind() {
    static kmk::pins::GateKind k(&kmk::kPinsTable);
    return k;
}
// one old call, recorded under its caller: refusals carry the store's words
void record(cg::Kind& k, KilnOwner owner, uint32_t act, const KilnGateKey& key, const char* source, KilnResult rc, const KilnMarkerResult* r) {
    const bool ok = rc == KILN_OK && r && r->status == KILN_MARKER_ACCEPTED;
    if (ok) k.noted(owner, act, key, source, {}, "{\"affected\":" + std::to_string(r->affected) + "}");
    else k.noted(owner, act, key, source, {}, {}, KILN_GATE_REFUSED,
                 std::string("gate:refused: ") + (r && r->reason[0] ? r->reason : ("kiln.markers answered " + std::to_string(rc)).c_str()));
}
std::string text_of(const KilnMarkerResult& r, KilnResult rc) { return r.reason[0] ? std::string(r.reason) : "kiln.markers answered " + std::to_string(rc); }
void gate_remove(void*, kiln::gate::actions::Call& c) {
    const std::string key = c.args.text("key");
    KilnMarkerResult r{};
    r.size = sizeof r;
    const bool local = c.key.kind == KILN_GATE_KEY_WORLD;
    const KilnResult rc = local ? g_store.remove_local(c.w.owner, KilnStr{key.data(), key.size()}, &r)
                                : kmk::link_unsend(c.w.owner, static_cast<KilnEntity>(c.key.a), KilnStr{key.data(), key.size()}, &r);
    if (rc != KILN_OK || r.status != KILN_MARKER_ACCEPTED) return c.refuse("gate:refused: " + text_of(r, rc));
    c.applied(cg::receipt("removed", r.affected > 0));
}
void gate_clear(void*, kiln::gate::actions::Call& c) {
    KilnMarkerResult r{};
    r.size = sizeof r;
    const bool local = c.key.kind == KILN_GATE_KEY_WORLD;
    const KilnResult rc = local ? g_store.clear_local(c.w.owner, &r) : kmk::link_clear_sent(c.w.owner, static_cast<KilnEntity>(c.key.a), &r);
    if (rc != KILN_OK || r.status != KILN_MARKER_ACCEPTED) return c.refuse("gate:refused: " + text_of(r, rc));
    c.applied(cg::receipt("cleared", true));
}
// playerMarkers' suppress: hides one of the calling mod's sent markers from the recipient (kiln.markers suppress_sent, as
// Kiln.Markers' SuppressSent; the server's tick thread, where the server turn runs); unsend or clear shows it again
void gate_suppress(void*, kiln::gate::actions::Call& c) {
    const std::string key = c.args.text("key");
    KilnMarkerResult r{};
    r.size = sizeof r;
    const KilnResult rc = kmk::link_suppress_sent(c.w.owner, static_cast<KilnEntity>(c.key.a), KilnStr{key.data(), key.size()}, &r);
    if (rc != KILN_OK || r.status != KILN_MARKER_ACCEPTED) return c.refuse("gate:refused: " + text_of(r, rc));
    c.applied(cg::receipt("suppressed", true));
}
void attach_gate() {
    local_kind().table().on(gs::kLocalMarkersActRemove, &gate_remove, nullptr);
    local_kind().table().on(gs::kLocalMarkersActClear, &gate_clear, nullptr);
    player_kind().table().on(gs::kPlayerMarkersActUnsend, &gate_remove, nullptr);
    player_kind().table().on(gs::kPlayerMarkersActClear, &gate_clear, nullptr);
    player_kind().table().on(gs::kPlayerMarkersActSuppress, &gate_suppress, nullptr);
    const auto* gate = static_cast<const KilnGateInternalApi*>(g.api->service(cg::str(KILN_GATE_INTERNAL_SERVICE), KILN_GATE_INTERNAL_VERSION));
    const auto* acts = static_cast<const KilnGateActionsInternalApi*>(
        g.api->service(cg::str(KILN_GATE_ACTIONS_INTERNAL_SERVICE), KILN_GATE_ACTIONS_INTERNAL_VERSION));
    std::string a, b, c;
    const bool l = local_kind().attach(gate, acts, g.owner, &a), p = player_kind().attach(gate, acts, g.owner, &b),
               n = pins_kind().kind.attach(gate, acts, g.owner, &c);
    if (l && p && n) logf(KILN_LOG_INFO, "markers: localMarkers and personalPins (client-owned) and playerMarkers are kinds of the Gate");
    else {
        std::string why;
        for (const std::string* w : {&a, &b, &c})
            if (!w->empty() && why.find(*w) == std::string::npos) why += (why.empty() ? "" : "; ") + *w;
        logf(KILN_LOG_INFO, "markers: not on the Gate (%s)", why.c_str());
    }
}

KilnResult KILN_CALL t_set_local(KilnOwner owner, const KilnMarkerSpec* spec, KilnMarkerResult* r) {
    const KilnResult rc = g_store.set_local(owner, spec, r);
    record(local_kind(), owner, gs::kLocalMarkersActSet, cg::world_key(), "kiln.markers set_local", rc, r);
    return rc;
}
KilnResult KILN_CALL t_remove_local(KilnOwner owner, KilnStr key, KilnMarkerResult* r) {
    const KilnResult rc = g_store.remove_local(owner, key, r);
    record(local_kind(), owner, gs::kLocalMarkersActRemove, cg::world_key(), "kiln.markers remove_local", rc, r);
    return rc;
}
KilnResult KILN_CALL t_clear_local(KilnOwner owner, KilnMarkerResult* r) {
    const KilnResult rc = g_store.clear_local(owner, r);
    record(local_kind(), owner, gs::kLocalMarkersActClear, cg::world_key(), "kiln.markers clear_local", rc, r);
    return rc;
}
KilnResult KILN_CALL t_send(KilnOwner owner, KilnEntity to, const KilnMarkerSpec* spec, KilnMarkerResult* r) {
    const KilnResult rc = kmk::link_send(owner, to, spec, r);
    if (rc == KILN_OK && r && r->status == KILN_MARKER_ACCEPTED) {
        std::lock_guard l(g_sent_mu);
        if (g_sent.size() < 65536) ++g_sent[to];
    }
    record(player_kind(), owner, gs::kPlayerMarkersActSend, cg::entity(to), "kiln.markers send", rc, r);
    return rc;
}
KilnResult KILN_CALL t_unsend(KilnOwner owner, KilnEntity to, KilnStr key, KilnMarkerResult* r) {
    const KilnResult rc = kmk::link_unsend(owner, to, key, r);
    record(player_kind(), owner, gs::kPlayerMarkersActUnsend, cg::entity(to), "kiln.markers unsend", rc, r);
    return rc;
}
KilnResult KILN_CALL t_clear_sent(KilnOwner owner, KilnEntity to, KilnMarkerResult* r) {
    const KilnResult rc = kmk::link_clear_sent(owner, to, r);
    record(player_kind(), owner, gs::kPlayerMarkersActClear, cg::entity(to), "kiln.markers clear_sent", rc, r);
    return rc;
}
KilnResult KILN_CALL t_suppress_sent(KilnOwner owner, KilnEntity to, KilnStr key, KilnMarkerResult* r) {
    const KilnResult rc = kmk::link_suppress_sent(owner, to, key, r);
    record(player_kind(), owner, gs::kPlayerMarkersActSuppress, cg::entity(to), "kiln.markers suppress_sent", rc, r);
    return rc;
}
KilnResult KILN_CALL t_subscribe(KilnOwner owner, KilnMarkerChangedFn changed, KilnMarkerVisibilityFn visibility, KilnMarkerCatalogFn catalog,
                                 void* user, KilnHandle* out) {
    return g_subs.subscribe(owner, changed, visibility, catalog, user, out);  // KILN_ERR_REVOKED: bugs-1206
}
KilnResult KILN_CALL t_unsubscribe(KilnHandle handle) { return g_subs.unsubscribe(handle); }

KilnResult KILN_CALL t_set_local_ex(KilnOwner owner, const KilnMarkerSpecEx* spec, KilnMarkerResult* r) {
    if (!spec || spec->base.size < sizeof *spec) return KILN_ERR_INVALID_ARGUMENT;
    return t_set_local(owner, &spec->base, r);
}
KilnResult KILN_CALL t_send_ex(KilnOwner owner, KilnEntity to, const KilnMarkerSpecEx* spec, KilnMarkerResult* r) {
    if (!spec || spec->base.size < sizeof *spec || spec->image) return KILN_ERR_INVALID_ARGUMENT;
    return t_send(owner, to, &spec->base, r);
}

const KilnMarkersApi kTable = {{sizeof(KilnMarkersApi), KILN_MARKERS_VERSION},
                               &t_bind_owner, &t_release_owner, &t_catalog_count, &t_catalog_at, &t_catalog_resolve,
                               &t_world_epoch, &t_capture_anchor, &t_release_anchor, &t_set_local, &t_remove_local,
                               &t_clear_local, &t_send, &t_unsend, &t_clear_sent, &t_suppress_sent, &t_subscribe,
                               &t_unsubscribe, &t_set_local_ex, &t_send_ex};


void KILN_CALL on_ready(void*) {
    g_caps = static_cast<const KilnCapsApi*>(g.api->service(KM_STR(KILN_CAPS_SERVICE), KILN_CAPS_VERSION));
    if (g_caps && g_caps->header.size < sizeof(KilnCapsApi)) g_caps = nullptr;
    g_store.set_icon_check(&kmk::CatalogHolder::check, &g_catalog);
    if (g.side != KILN_SIDE_CLIENT) {
        // the catalog comes from the first verified Kiln client over the marker link: the row is on while the link can run,
        // and the catalog warms up (count 0, Markers.Icons.IsReady false) until that client's catalog is accepted
        g_catalog_reader = g.lifecycle && g.server_post;
        g_catalog_off = "a dedicated server has no marker resources and takes the catalog over the marker link, which needs the world lifecycle and the server world's step";
        g_catalog_off_reason = KILN_CAP_REASON_SYMBOL_MISSING;
    } else {
        // kiln.assets v1 with resource_read and the appended when_resources_ready (header.size covers it)
        g_assets = static_cast<const KilnAssetsApi*>(g.api->service(KM_STR(KILN_ASSETS_SERVICE), KILN_ASSETS_VERSION));
        constexpr size_t need = offsetof(KilnAssetsApi, when_resources_ready) + sizeof(g_assets->when_resources_ready);
        if (!g_assets || g_assets->header.size < need || !g_assets->resource_read || !g_assets->when_resources_ready) {
            g_assets = nullptr;
            g_catalog_off = "needs kiln.assets (resource_read and when_resources_ready)";
            g_catalog_off_reason = KILN_CAP_REASON_SERVICE_MISSING;
        } else {
            g_catalog_reader = true;
        }
    }
    report_rows();
    kmk::anchors_ready();
    kmk::surfaces_ready();
    kmk::link_ready();
    kmk::pins_ready();
    // Only a game client reads the catalog from its own resources (g_assets is set in its branch above). A dedicated
    // server's catalog reader is the marker link: g_catalog_reader is on there with g_assets null, nothing to register.
    if (g_assets && g_catalog_reader && g_assets->when_resources_ready(&on_resources_ready, nullptr) != KILN_OK) {
        g_catalog_reader = false;
        logf(KILN_LOG_WARN, "markers: kiln.assets' resources are off on this build: markers.catalog is off");
        report(kCatalog, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_SERVICE_MISSING, "kiln.assets' resources are off on this build");
    }
}

}  // namespace

// The link took a verified client's catalog on a dedicated server (glue.h): from here markers.catalog answers, and the
// server's subscribers get CatalogChanged (role 0) at the next server step.
void kmk::catalog_from_link() {
    static std::atomic<bool> s_once{false};
    const auto c = g_catalog.get();
    if (!c || s_once.exchange(true)) return;
    g_catalog_reader = true;
    report(kCatalog, KILN_CAP_AVAILABLE, KILN_CAP_REASON_NONE, "");
    KilnMarkerCatalogChange ch{};
    ch.size = sizeof ch;
    ch.ready = 1;
    ch.count = static_cast<uint32_t>(c->rows.size());
    ch.generation = g_catalog.generation();
    g_store.post_catalog(kmk::kRoleServer, ch);
    logf(KILN_LOG_INFO, "markers: icon catalog: %u marker types with an icon, %u for the map, sha256 %s (from a verified Kiln client)", ch.count,
         c->map_rows(), c->digest_hex().c_str());
}

// kiln.markers.map v1 (abi/services/kiln_markers_map.h): the rows the last client step put on the map (map_hits.h)
KilnResult KILN_CALL t_map_rows(KilnMarkerMapRow* rows, uint32_t capacity, uint32_t* count, uint64_t* step) {
    try {
        return kmk::map_hits().copy(rows, capacity, count, step);
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}
// v2 (lane gel-native-map): the rules on the game's own map rows and their snapshot (surfaces.cpp, game_rows.h)
KilnResult KILN_CALL t_set_game_rules(KilnOwner owner, const KilnMarkerGameRule* rules, uint32_t count) {
    try {
        return kmk::game_rules_set(owner, rules, count);
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}
KilnResult KILN_CALL t_game_rows(KilnMarkerGameRow* rows, uint32_t capacity, uint32_t* count, uint64_t* step) {
    try {
        return kmk::game_rows_copy(rows, capacity, count, step);
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}
KilnResult KILN_CALL t_game_rows_detail(KilnMarkerGameRowDetail* rows, uint32_t capacity, uint32_t* count, uint64_t* step) {
    try { return kmk::game_rows_detail_copy(rows, capacity, count, step); }
    catch (...) { return KILN_ERR_INTERNAL; }
}
const KilnMarkersMapApi kMapTable = {{sizeof(KilnMarkersMapApi), KILN_MARKERS_MAP_VERSION}, &t_map_rows, &t_set_game_rules,
                                     &t_game_rows, &t_game_rows_detail};

extern "C" KILN_EXPORT KilnResult KILN_CALL kiln_plugin_main(const KilnApi* api, KilnOwner owner, KilnPluginInfo* info) {
    if (api->abi_version != KILN_ABI_VERSION || api->size < sizeof(KilnApi)) return KILN_ERR_UNAVAILABLE;
    g.api = api;
    g.owner = owner;
    g.store = &g_store;
    g.subs = &g_subs;
    g.catalog = &g_catalog;
    g.sw = &g_switches;
    info->id = KM_STR(KILN_MARKERS_SERVICE);
    info->version = KilnStr{"1", 1};
    info->on_ready = &on_ready;
    g.side = api->side();
    KilnBuildInfo build{};
    build.size = sizeof build;
    if (api->build_info(&build) == KILN_OK) g.exe.assign(build.exe_sha256, strnlen(build.exe_sha256, sizeof build.exe_sha256));
    // Session only: every store is bound to a world, so without the lifecycle there is no store (chapter 04 §4.2).
    KilnHandle h = 0;
    g.lifecycle = api->feature && api->feature(KM_STR("world.lifecycle")) && api->subscribe_world(owner, &on_world, nullptr, &h) == KILN_OK;
    if (!g.lifecycle) logf(KILN_LOG_WARN, "markers: the world lifecycle is unavailable on this build: markers.local and markers.send are off");
    if (g.side == KILN_SIDE_CLIENT) {
        KilnHandle pre = 0;
        g_client_pre = api->subscribe_world_tick(owner, KILN_WORLD_CLIENT, KILN_TICK_PRE, &on_client_pre, nullptr, &pre) == KILN_OK;
        KilnHandle p = 0;
        g_client_post = api->subscribe_world_tick(owner, KILN_WORLD_CLIENT, KILN_TICK_POST, &on_client_post, nullptr, &p) == KILN_OK;
        g.client_post = g_client_post;
        if (!g_client_post) logf(KILN_LOG_WARN, "markers: the client world's step could not be subscribed: markers.local is off");
    }
    // the server world's Post: a dedicated server, and the server world of a hosting client
    KilnHandle sp = 0;
    g_server_post = api->subscribe_world_tick(owner, KILN_WORLD_SERVER, KILN_TICK_POST, &on_server_post, nullptr, &sp) == KILN_OK;
    g.server_post = g_server_post;
    if (!g_server_post) logf(KILN_LOG_WARN, "markers: the server world's step could not be subscribed: markers.send is off");
    g.server_post = g_server_post;
    g_switches.local = g.side == KILN_SIDE_CLIENT && g.lifecycle && g_client_post;
    kmk::anchors_start();
    kmk::pins_start(g_client_pre);
    attach_gate();  // the Gate's localMarkers and playerMarkers (a core without the Gate: nothing changes)
    if (!kiln::retire::attach(api, owner, &owner_retiring))
        logf(KILN_LOG_WARN, "markers: kiln.hooks has no owner cleanup: a revoked owner's markers stay until release_owner");
    KilnResult rc = api->register_service(owner, KM_STR(KILN_MARKERS_SERVICE), &kTable);
    if (rc != KILN_OK) return rc;
    rc = api->register_service(owner, KM_STR(KILN_PINS_SERVICE), &kmk::kPinsTable);
    if (rc != KILN_OK) return rc;
    rc = api->register_service(owner, KM_STR(KILN_MARKERS_BRIDGE_SERVICE), &kmk::kBridgeTable);
    if (rc != KILN_OK) logf(KILN_LOG_WARN, "markers: kiln.markers.bridge was not registered (%d): the built-in receiver cannot attach", rc);
    // kiln.markers.map (issue 154): the rows on the map, for Kiln.Map's hit test; a game client's only
    if (g.side == KILN_SIDE_CLIENT) {
        rc = api->register_service(owner, KM_STR(KILN_MARKERS_MAP_SERVICE), &kMapTable);
        if (rc != KILN_OK) logf(KILN_LOG_WARN, "markers: kiln.markers.map was not registered (%d): map clicks see no Kiln marker", rc);
    }
    return KILN_OK;
}
