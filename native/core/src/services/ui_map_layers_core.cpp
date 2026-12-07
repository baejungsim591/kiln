// SPDX-License-Identifier: MIT
// kiln.map v4's pure parts: map layers (see ui_map_layers_core.h). Kiln's lock (mu_) guards the table; no game call, no
// seam resolve and no layer callback runs under it (a callback may call every slot). Layers are shared_ptrs: a draw pass
// keeps the ones it draws alive while another thread destroys them; their atomic dead flag stops what starts later, and
// the in_call / dead handshake (Layer) ends a layer without waiting: its pool and release(user) go exactly once, after
// its last callback returned.
#include "ui_map_layers_core.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace kiln::uivalues::maplayers {

namespace {
bool finite(double d) { return std::isfinite(d); }
// a quad part thinner than this (UI units) shows nothing: it only stands for a tile ending exactly at the map's edge
constexpr double kNothing = 1e-6;

void copy_text(char* dst, size_t cap, const std::string& s) {
    const size_t n = std::min(s.size(), cap - 1);
    std::memcpy(dst, s.data(), n);
    dst[n] = 0;
}
}  // namespace

// ---- geometry ----
bool view_ok(const ViewNumbers& v) {
    const double all[] = {v.map_x, v.map_y, v.map_w, v.map_h, v.clip_x, v.clip_y, v.clip_w, v.clip_h, v.world_w, v.world_d,
                          v.pixels_per_unit};
    for (double d : all)
        if (!finite(d)) return false;
    return v.map_w > 0 && v.map_h > 0 && v.clip_w > 0 && v.clip_h > 0 && v.world_w > 0 && v.world_d > 0;
}

bool visible_rect(const ViewNumbers& v, double out[4]) {
    if (!view_ok(v)) return false;
    const double x0 = std::max(v.clip_x, v.map_x), x1 = std::min(v.clip_x + v.clip_w, v.map_x + v.map_w);
    const double y0 = std::max(v.clip_y, v.map_y), y1 = std::min(v.clip_y + v.clip_h, v.map_y + v.map_h);
    if (!(x1 - x0 > kNothing) || !(y1 - y0 > kNothing)) return false;
    out[0] = x0, out[1] = y0, out[2] = x1 - x0, out[3] = y1 - y0;
    return true;
}

KilnMapWorldBounds visible_world(const ViewNumbers& v) {
    double r[4];
    if (!visible_rect(v, r)) return {};
    KilnMapWorldBounds b;
    b.min_x = (r[0] - v.map_x) / v.map_w * v.world_w;
    b.max_x = (r[0] + r[2] - v.map_x) / v.map_w * v.world_w;
    b.max_z = v.world_d - (r[1] - v.map_y) / v.map_h * v.world_d;
    b.min_z = v.world_d - (r[1] + r[3] - v.map_y) / v.map_h * v.world_d;
    return b;
}

double pixels_per_metre(const ViewNumbers& v) {
    if (!view_ok(v) || !(v.pixels_per_unit > 0)) return 0;
    return v.map_w / v.world_w * v.pixels_per_unit;
}

bool bounds_ok(const KilnMapWorldBounds* b) {
    return b && finite(b->min_x) && finite(b->min_z) && finite(b->max_x) && finite(b->max_z) && b->max_x > b->min_x &&
           b->max_z > b->min_z;
}

bool tile_quad(const ViewNumbers& v, const KilnMapWorldBounds& b, TileQuad* out) {
    double r[4];
    if (!bounds_ok(&b) || !visible_rect(v, r)) return false;
    // MapView's projection: x east from the map's left edge, z north from its bottom edge (the north edge at the top)
    const double x0 = v.map_x + b.min_x * v.map_w / v.world_w, x1 = v.map_x + b.max_x * v.map_w / v.world_w;
    const double y0 = v.map_y + (v.world_d - b.max_z) * v.map_h / v.world_d;
    const double y1 = v.map_y + (v.world_d - b.min_z) * v.map_h / v.world_d;
    if (!finite(x0) || !finite(x1) || !finite(y0) || !finite(y1) || !(x1 > x0) || !(y1 > y0)) return false;
    const double cx0 = std::max(x0, r[0]), cx1 = std::min(x1, r[0] + r[2]);
    const double cy0 = std::max(y0, r[1]), cy1 = std::min(y1, r[1] + r[3]);
    if (!(cx1 - cx0 > kNothing) || !(cy1 - cy0 > kNothing)) return false;
    out->rect[0] = static_cast<float>(cx0);
    out->rect[1] = static_cast<float>(cy0);
    out->rect[2] = static_cast<float>(cx1 - cx0);
    out->rect[3] = static_cast<float>(cy1 - cy0);
    out->u0 = cx0 > x0 ? static_cast<float>((cx0 - x0) / (x1 - x0)) : 0.f;
    out->u1 = cx1 < x1 ? static_cast<float>((cx1 - x0) / (x1 - x0)) : 1.f;
    out->v0 = cy0 > y0 ? static_cast<float>((cy0 - y0) / (y1 - y0)) : 0.f;
    out->v1 = cy1 < y1 ? static_cast<float>((cy1 - y0) / (y1 - y0)) : 1.f;
    return true;
}

uint32_t alpha_of(float t) {
    if (!(t > 0)) return 255;  // also NaN (never stored: desc_ok refuses it)
    if (!(t < 1)) return 0;
    return static_cast<uint32_t>(std::lround(255.0 * (1.0 - static_cast<double>(t))));
}

uint64_t colour_of(float t) {
    const float brightness = 1.0f;
    uint32_t b;
    std::memcpy(&b, &brightness, 4);
    return (static_cast<uint64_t>(b) << 32) | (alpha_of(t) << 24) | 0xffffffu;
}

uint64_t uv_of(float u, float v) {
    uint32_t a, b;
    std::memcpy(&a, &u, 4);
    std::memcpy(&b, &v, 4);
    return (static_cast<uint64_t>(b) << 32) | a;
}

bool desc_ok(const KilnMapLayerDesc* d, std::string* name) {
    if (!d || d->size < sizeof(KilnMapLayerDesc)) return false;
    if (d->fog != KILN_MAP_LAYER_BELOW_FOG && d->fog != KILN_MAP_LAYER_ABOVE_FOG) return false;
    if (!std::isfinite(d->transparency) || d->transparency < 0 || d->transparency > 1) return false;
    if (!d->display_name.ptr || d->display_name.len == 0) return false;
    size_t n = d->display_name.len;
    const char* p = d->display_name.ptr;
    if (n > KILN_MAP_LAYER_NAME - 1) {
        n = KILN_MAP_LAYER_NAME - 1;
        // keep whole characters: back up over a character the cut would split (UTF-8 continuation bytes 10xxxxxx)
        size_t k = n;
        while (k > 0 && (static_cast<unsigned char>(p[k]) & 0xc0) == 0x80) --k;
        if (k > 0) n = k;
    }
    if (name) name->assign(p, n);
    return true;
}

// ---- the table ----
Layers::LayerPtr Layers::find_locked(KilnHandle h) const {
    const auto it = layers_.find(h);
    if (it == layers_.end() || it->second->dead.load()) return nullptr;
    return it->second;
}

bool Layers::usable_seam(const KilnNativeImageApi** out) {
    const KilnNativeImageApi* s = e_.seam();
    if (!s || s->header.size < sizeof(KilnNativeImageApi) || s->header.version < KILN_NATIVE_IMAGE_VERSION) return false;
    *out = s;
    return true;
}

KilnHandle Layers::pool_of(const LayerPtr& l) {
    if (const KilnHandle p = l->pool.load()) return p;
    const KilnNativeImageApi* s = nullptr;
    if (!usable_seam(&s)) return 0;
    // under mu_: finish() takes the pool under it after the layer is marked dead, so a pool is never made for a dead layer
    // and never leaked; pool_create only takes the seam's own lock
    std::lock_guard l_(mu_);
    if (l->dead.load()) return 0;
    if (const KilnHandle p = l->pool.load()) return p;
    KilnHandle p = 0;
    if (s->pool_create(l->owner, &p) != KILN_OK || !p) return 0;
    l->pool.store(p);
    if (l->flags & KILN_MAP_LAYER_HIDDEN) s->set_idle(p, 1);
    return p;
}

void Layers::end(const LayerPtr& l) {
    l->dead.store(true);  // seq_cst: before the in_call read (the draw pass sets in_call, then reads dead)
    if (!l->in_call.load()) finish(l);
    // else: the draw pass finishes it once the running callback returned (its post-call dead read sees this store)
}

void Layers::finish(const LayerPtr& l) {
    if (l->finished.exchange(true)) return;
    KilnHandle p;
    {
        std::lock_guard g(mu_);  // pool_of checks dead under it: no pool is made after this
        p = l->pool.exchange(0);
    }
    const KilnNativeImageApi* s = nullptr;
    if (p && usable_seam(&s)) s->pool_destroy(p);
    if (l->release && !e_.release(l->release, l->user)) {
        const std::string why = "map layer '" + l->name + "' faulted in its release callback";
        e_.log(KILN_LOG_ERROR, why.c_str());
    }
}

std::string Layers::reason_locked() const {
    if (faulted_.load() || state_ == State::off)
        return why_.empty() ? "map layers are off for this session" : why_;
    if (state_ == State::waiting) return why_.empty() ? "map layers have not started yet" : why_;
    return {};
}

void Layers::fault_off(const char* why) {
    if (faulted_.exchange(true)) return;
    {
        std::lock_guard g(mu_);
        state_ = State::off;
        why_ = why;
    }
    e_.log(KILN_LOG_ERROR, why);
    e_.off(why);
}

void Layers::set_state(State s, const std::string& why) {
    std::lock_guard g(mu_);
    if (faulted_.load()) return;  // a game call faulted: off for the session, with that reason
    state_ = s;
    why_ = why;
}

State Layers::state() const {
    std::lock_guard g(mu_);
    return faulted_.load() ? State::off : state_;
}

KilnResult Layers::create(KilnOwner owner, const KilnMapLayerDesc* desc, KilnMapLayerDrawFn draw,
                          KilnMapLayerReleaseFn release, void* user, KilnHandle* out) {
    if (!owner || !desc || !draw || !out) return KILN_ERR_INVALID_ARGUMENT;
    std::string name;
    if (!desc_ok(desc, &name)) return KILN_ERR_INVALID_ARGUMENT;
    if (state() == State::off) return KILN_ERR_UNAVAILABLE;
    if (!e_.owner_alive(owner)) return KILN_ERR_REVOKED;
    auto l = std::make_shared<Layer>();
    l->owner = owner;
    l->fn = draw;
    l->release = release;
    l->user = user;
    l->fog = desc->fog;
    l->flags = desc->flags;
    l->sort_order = desc->sort_order;
    l->transparency = desc->transparency;
    l->name = std::move(name);
    std::lock_guard g(mu_);
    if (!e_.owner_alive(owner)) return KILN_ERR_REVOKED;  // retirement may have finished before insertion
    l->handle = next_handle_++;
    l->seq = next_seq_++;
    layers_.emplace(l->handle, l);
    *out = l->handle;
    return KILN_OK;
}

KilnResult Layers::update(KilnHandle layer, const KilnMapLayerDesc* desc) {
    if (!desc) return KILN_ERR_INVALID_ARGUMENT;
    if (state() == State::off) return KILN_ERR_UNAVAILABLE;
    std::string name;
    const bool ok = desc_ok(desc, &name);
    KilnHandle pool = 0;
    bool idle_changed = false, idle = false;
    {
        std::lock_guard g(mu_);
        const LayerPtr l = find_locked(layer);
        if (!l) return KILN_ERR_NOT_FOUND;
        if (!ok) return KILN_ERR_INVALID_ARGUMENT;
        idle = (desc->flags & KILN_MAP_LAYER_HIDDEN) != 0;
        idle_changed = idle != ((l->flags & KILN_MAP_LAYER_HIDDEN) != 0);
        l->fog = desc->fog;
        l->flags = desc->flags;
        l->sort_order = desc->sort_order;
        l->transparency = desc->transparency;
        l->name = std::move(name);
        pool = l->pool.load();
    }
    const KilnNativeImageApi* s = nullptr;
    if (idle_changed && pool && usable_seam(&s)) s->set_idle(pool, idle ? 1 : 0);
    return KILN_OK;
}

KilnResult Layers::destroy(KilnHandle layer) {
    // also while off: a layer can always be ended (and its release runs)
    LayerPtr l;
    {
        std::lock_guard g(mu_);
        l = find_locked(layer);
        if (!l) return KILN_ERR_NOT_FOUND;
        layers_.erase(layer);
    }
    end(l);
    return KILN_OK;
}

void Layers::owner_retired(KilnOwner owner) {
    std::vector<LayerPtr> gone;
    {
        std::lock_guard g(mu_);
        for (auto it = layers_.begin(); it != layers_.end();) {
            if (it->second->owner == owner) {
                gone.push_back(std::move(it->second));
                it = layers_.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (const auto& l : gone) end(l);
}

void Layers::next_generation(const char* why) {
    // The generation first, then the seam's clear (as layer_clear): a supply racing this is refused or taken back
    // (supply), and a tile of the older generation that landed after the seam dropped its images never shows.
    std::vector<KilnHandle> pools;
    {
        std::lock_guard g(mu_);
        for (auto& [h, l] : layers_) {
            l->generation.fetch_add(1);
            if (const KilnHandle p = l->dead.load() ? 0 : l->pool.load()) pools.push_back(p);
        }
    }
    const KilnNativeImageApi* s = nullptr;
    if (!pools.empty() && usable_seam(&s))
        for (const KilnHandle p : pools) s->clear(p);
    (void)why;
}

void Layers::seen_epoch(uint32_t epoch) {
    const bool moved = epoch_known_ && epoch != epoch_;  // inequality: the epoch wraps
    epoch_ = epoch;
    epoch_known_ = true;
    if (moved) next_generation("Kiln's native images dropped their images (their epoch moved)");
}

uint64_t Layers::generation(KilnHandle layer) const {
    std::lock_guard g(mu_);
    const LayerPtr l = find_locked(layer);
    return l ? l->generation.load() : 0;
}

KilnResult Layers::supply(KilnHandle layer, uint64_t generation, uint64_t key, uint32_t width, uint32_t height,
                          const uint8_t* rgba8, uint64_t bytes, uint32_t stride, uint32_t* status, uint32_t* why) {
    if (!rgba8 || !status || !why) return KILN_ERR_INVALID_ARGUMENT;
    if (state() == State::off) return KILN_ERR_UNAVAILABLE;
    LayerPtr l;
    {
        std::lock_guard g(mu_);
        l = find_locked(layer);
    }
    if (!l) return KILN_ERR_NOT_FOUND;
    if (!e_.owner_alive(l->owner)) return KILN_ERR_REVOKED;
    auto answer = [&](uint32_t st, uint32_t wy) {
        *status = st;
        *why = wy;
        return KILN_OK;
    };
    // every check before a byte of rgba8 is read (checked arithmetic, 64-bit)
    const uint64_t gen = l->generation.load();
    if (generation != gen) return answer(KILN_MAP_SUPPLY_REFUSED, KILN_MAP_SUPPLY_WHY_STALE);
    if (!key) return answer(KILN_MAP_SUPPLY_REFUSED, KILN_MAP_SUPPLY_WHY_BAD_KEY);
    const uint64_t row = static_cast<uint64_t>(width) * 4;  // < 2^34
    if (!width || !height || row > UINT32_MAX) return answer(KILN_MAP_SUPPLY_REFUSED, KILN_MAP_SUPPLY_WHY_BAD_SIZE);
    if (stride && stride < row) return answer(KILN_MAP_SUPPLY_REFUSED, KILN_MAP_SUPPLY_WHY_BAD_STRIDE);
    const uint64_t step = stride ? stride : row;  // <= UINT32_MAX
    const uint64_t rows = static_cast<uint64_t>(height) - 1;
    if (rows > (UINT64_MAX - row) / step) return answer(KILN_MAP_SUPPLY_REFUSED, KILN_MAP_SUPPLY_WHY_BAD_SIZE);
    if (bytes < rows * step + row) return answer(KILN_MAP_SUPPLY_REFUSED, KILN_MAP_SUPPLY_WHY_SHORT_BUFFER);
    const KilnNativeImageApi* s = nullptr;
    if (!usable_seam(&s)) return answer(KILN_MAP_SUPPLY_DEFERRED, KILN_MAP_SUPPLY_WHY_NOT_READY);
    const KilnHandle pool = pool_of(l);
    if (!pool) {
        if (l->dead.load()) return answer(KILN_MAP_SUPPLY_REFUSED, KILN_MAP_SUPPLY_WHY_LAYER_REMOVED);
        return answer(KILN_MAP_SUPPLY_DEFERRED, KILN_MAP_SUPPLY_WHY_NOT_READY);
    }
    uint32_t st = 0, wy = 0;
    if (s->supply(pool, key, width, height, rgba8, stride, &st, &wy) != KILN_OK) {
        if (l->dead.load()) return answer(KILN_MAP_SUPPLY_REFUSED, KILN_MAP_SUPPLY_WHY_LAYER_REMOVED);
        return answer(KILN_MAP_SUPPLY_DEFERRED, KILN_MAP_SUPPLY_WHY_NOT_READY);
    }
    // A layer_clear (or a world change) while the seam copied: its clear may have run before this key arrived, so the
    // older generation's pixels are taken back out (at worst a newer supply of the same key reads MISSING once and the
    // mod supplies it again; never an old picture).
    if (st == KILN_MAP_SUPPLY_ACCEPTED && l->generation.load() != gen) {
        s->release(pool, key);
        return answer(KILN_MAP_SUPPLY_REFUSED, KILN_MAP_SUPPLY_WHY_STALE);
    }
    // the seam answers in kiln.map's own numbers (kiln_native_image.h); one kiln.map does not know is "not now"
    // (decision 4: over its pending budget the seam answers DEFERRED with BUSY)
    if (st < KILN_MAP_SUPPLY_ACCEPTED || st > KILN_MAP_SUPPLY_REFUSED || wy > KILN_MAP_SUPPLY_WHY_BUSY)
        return answer(KILN_MAP_SUPPLY_DEFERRED, KILN_MAP_SUPPLY_WHY_NOT_READY);
    return answer(st, wy);
}

KilnResult Layers::release_tile(KilnHandle layer, uint64_t key) {
    if (state() == State::off) return KILN_ERR_UNAVAILABLE;
    KilnHandle pool;
    {
        std::lock_guard g(mu_);
        const LayerPtr l = find_locked(layer);
        if (!l) return KILN_ERR_NOT_FOUND;
        pool = l->pool.load();
    }
    const KilnNativeImageApi* s = nullptr;
    if (pool && usable_seam(&s)) s->release(pool, key);
    return KILN_OK;
}

KilnResult Layers::clear(KilnHandle layer) {
    if (state() == State::off) return KILN_ERR_UNAVAILABLE;
    KilnHandle pool;
    {
        std::lock_guard g(mu_);
        const LayerPtr l = find_locked(layer);
        if (!l) return KILN_ERR_NOT_FOUND;
        l->generation.fetch_add(1);  // before the seam's clear: a supply racing it is taken back (supply)
        pool = l->pool.load();
    }
    const KilnNativeImageApi* s = nullptr;
    if (pool && usable_seam(&s)) s->clear(pool);
    return KILN_OK;
}

KilnResult Layers::info(KilnHandle layer, KilnMapLayerInfo* out) {
    if (!out || out->size < sizeof(KilnMapLayerInfo)) return KILN_ERR_INVALID_ARGUMENT;
    KilnMapLayerInfo i{};
    i.size = sizeof i;
    std::string name = "Map layers", reason;
    KilnHandle pool = 0;
    bool layer_faulted = false;
    {
        std::lock_guard g(mu_);
        reason = reason_locked();
        if (layer) {
            const LayerPtr l = find_locked(layer);
            if (!l) return KILN_ERR_NOT_FOUND;
            i.fog = l->fog;
            i.flags = l->flags;
            i.sort_order = l->sort_order;
            i.transparency = l->transparency;
            name = l->name;
            pool = l->pool.load();
            layer_faulted = l->faulted.load();
        }
    }
    // the seam's stats: the layer's pool, or every pool for layer 0 (pools are kiln.map's layers one to one)
    const KilnNativeImageApi* s = nullptr;
    const bool have_seam = usable_seam(&s);
    KilnNativeImageStatus st{};
    st.size = sizeof st;
    const bool have_status = have_seam && (pool || !layer) && s->status(pool, &st) == KILN_OK;
    if (have_status) {
        // tiles held, ready or pending (images counts GPU images only: a waiting copy has none, a retired one no tile);
        // a seam that filled only the v1 record has no tile count, and its image count is the nearest
        i.tiles = st.size >= sizeof st ? st.tiles : st.images;
        i.pending = st.pending;
        i.gpu_bytes = st.gpu_bytes;
        i.uploaded = st.uploaded;
        i.evicted = st.evicted;
    }
    if (reason.empty() && !have_seam) reason = "Kiln's native images (kiln-ui's kiln.ui.native_image) are not loaded";
    if (reason.empty() && have_seam) {
        KilnNativeImageStatus all{};
        all.size = sizeof all;
        if (have_status && !layer) all = st;
        else if (s->status(0, &all) != KILN_OK) all.available = 0, std::snprintf(all.reason, sizeof all.reason, "%s",
                                                                                 "Kiln's native images did not answer");
        if (!all.available) {
            all.reason[sizeof all.reason - 1] = 0;
            reason = all.reason[0] ? all.reason : "Kiln's native images are off";
        }
    }
    if (reason.empty() && layer_faulted) reason = "this layer's draw callback faulted; it is off for this session";
    i.available = reason.empty() ? 1 : 0;
    copy_text(i.display_name, sizeof i.display_name, name.empty() ? std::string("Map layer") : name);
    copy_text(i.reason, sizeof i.reason, reason);
    std::memcpy(out, &i, sizeof i);
    return KILN_OK;
}

bool Layers::any_visible() const {
    std::lock_guard g(mu_);
    for (const auto& [h, l] : layers_)
        if (!l->dead.load() && !l->faulted.load() && !(l->flags & KILN_MAP_LAYER_HIDDEN)) return true;
    return false;
}

size_t Layers::count() const {
    std::lock_guard g(mu_);
    return layers_.size();
}

void Layers::reset() {
    std::lock_guard g(mu_);
    for (auto& [h, l] : layers_) l->dead.store(true);
    layers_.clear();
    state_ = State::waiting;
    why_.clear();
    faulted_.store(false);
    cur_frame_ = nullptr;
    cur_ = nullptr;
    cur_pass_ = nullptr;
    epoch_ = 0;
    epoch_known_ = false;
}

// ---- the draw pass (main thread) ----
void Layers::draw(const DrawPass& p) {
    DrawStats* const st = p.stats;
    if (state() != State::on) {
        if (st) st->stop = DrawStats::state_not_on;
        return;
    }
    if (!view_ok(p.numbers)) {
        if (st) st->stop = DrawStats::bad_numbers;
        return;
    }
    std::vector<Drawn> list;
    {
        std::lock_guard g(mu_);
        for (const auto& [h, l] : layers_) {
            if (l->dead.load() || l->faulted.load() || (l->flags & KILN_MAP_LAYER_HIDDEN)) continue;
            list.push_back({l, l->fog, l->sort_order, l->seq, l->transparency});
        }
    }
    if (list.empty()) {
        if (st) st->stop = DrawStats::no_layers;
        return;
    }
    if (st) st->eligible = static_cast<uint32_t>(list.size());
    // The native images' epoch, once a frame before any callback (from any drawn layer's pool: one number for every
    // pool): when it moved, every image a layer drew is gone, so every layer starts its next generation now and this
    // frame's callbacks carry it. No pool yet: no layer holds an image, nothing to read.
    {
        const KilnNativeImageApi* s = nullptr;
        KilnHandle pool = 0;
        for (const Drawn& d : list)
            if ((pool = d.layer->pool.load()) != 0) break;
        KilnNativeImageUse use{};
        use.size = sizeof use;
        if (pool && usable_seam(&s) && s->resolve(pool, 0, p.widget, &use) == KILN_OK) seen_epoch(use.epoch);
    }
    std::sort(list.begin(), list.end(), [](const Drawn& a, const Drawn& b) {
        if (a.fog != b.fog) return a.fog < b.fog;  // BelowFog (0) first
        if (a.sort_order != b.sort_order) return a.sort_order < b.sort_order;
        return a.seq < b.seq;
    });
    KilnMapLayerFrame f{};
    f.size = sizeof f;
    f.screen = p.screen;
    f.view = p.view;
    f.frame = p.frame;
    f.visible = visible_world(p.numbers);
    f.pixels_per_metre = pixels_per_metre(p.numbers);
    if (st) st->visible = f.visible, st->pixels_per_metre = f.pixels_per_metre;
    size_t i = 0;
    for (const uint32_t placement : {static_cast<uint32_t>(KILN_MAP_LAYER_BELOW_FOG),
                                     static_cast<uint32_t>(KILN_MAP_LAYER_ABOVE_FOG)}) {
        const size_t first = i;
        while (i < list.size() && list[i].fog == placement) ++i;
        if (i == first) continue;
        const uint8_t sub = placement == KILN_MAP_LAYER_BELOW_FOG ? p.below_fog : p.fog;
        if (!e_.push(sub)) {
            fault_off("map layers: the game's sub-layer push faulted; map layers are off for this session");
            return;
        }
        for (size_t k = first; k < i && !faulted_.load(); ++k) {
            const Drawn& d = list[k];
            Layer& l = *d.layer;
            if (l.faulted.load() || !e_.owner_alive(l.owner)) continue;
            // The start of a call (seq_cst): in_call first, then dead. An end that returned before this dead read is
            // never followed by a call; an end that read in_call set leaves the finish to the post-call read below.
            l.in_call.store(true);
            if (!l.dead.load()) {
                f.layer = l.handle;
                f.generation = l.generation.load();
                cur_frame_ = &f;
                cur_ = &d;
                cur_pass_ = &p;
                const bool ok = e_.call(l.fn, &f, l.user);
                cur_frame_ = nullptr;
                cur_ = nullptr;
                cur_pass_ = nullptr;
                if (st) ++st->called;
                if (!ok) {
                    if (st) ++st->faulted;
                    l.faulted.store(true);
                    std::string name;
                    {
                        std::lock_guard g(mu_);
                        name = l.name;
                    }
                    std::string why = "map layer '" + name + "' faulted in its draw callback; it is off for this session";
                    e_.log(KILN_LOG_ERROR, why.c_str());
                }
            }
            l.in_call.store(false);
            if (l.dead.load()) finish(d.layer);  // ended during the call (or just before it): finish it now, once
        }
        if (!e_.pop()) {
            fault_off("map layers: the game's sub-layer pop faulted; map layers are off for this session");
            return;
        }
        if (faulted_.load()) return;
    }
}

KilnResult Layers::draw_tile(const KilnMapLayerFrame* frame, uint64_t key, const KilnMapWorldBounds* bounds,
                             uint32_t* tile) {
    if (!e_.main_thread()) return KILN_ERR_WRONG_THREAD;
    if (faulted_.load()) return KILN_ERR_UNAVAILABLE;
    if (!frame || !bounds || !tile || frame != cur_frame_ || !cur_ || !cur_pass_) return KILN_ERR_INVALID_ARGUMENT;
    if (!key || !bounds_ok(bounds)) return KILN_ERR_INVALID_ARGUMENT;
    const Drawn& d = *cur_;
    const DrawPass& p = *cur_pass_;
    // a layer destroyed (or retired) inside its own callback: its pool is gone, nothing to draw
    const KilnHandle pool = d.layer->dead.load() ? 0 : d.layer->pool.load();
    const KilnNativeImageApi* s = nullptr;
    DrawStats* const st = p.stats;
    if (!pool || !usable_seam(&s)) {
        *tile = KILN_MAP_TILE_MISSING;
        if (st) ++st->missing;
        return KILN_OK;
    }
    // resolved also when nothing of it shows: the seam stamps the image's use (it stays held while the layer draws it)
    KilnNativeImageUse use{};
    use.size = sizeof use;
    if (s->resolve(pool, key, p.widget, &use) != KILN_OK) {
        *tile = KILN_MAP_TILE_MISSING;
        if (st) ++st->missing;
        return KILN_OK;
    }
    seen_epoch(use.epoch);  // moved during this frame (a renderer change, the images off): the next generation now
    if (use.state == KILN_NIMG_MISSING) {
        *tile = KILN_MAP_TILE_MISSING;
        if (st) ++st->missing;
        return KILN_OK;
    }
    if (use.state != KILN_NIMG_READY) {
        *tile = KILN_MAP_TILE_PENDING;
        if (st) ++st->pending;
        return KILN_OK;
    }
    TileQuad q;
    if (tile_quad(p.numbers, *bounds, &q) && alpha_of(d.transparency) >= 1) {
        if (!e_.draw(p.widget, q.rect, use.ui_id, uv_of(q.u0, q.v0), uv_of(q.u1, q.v1), colour_of(d.transparency))) {
            fault_off("map layers: the game's image draw faulted; map layers are off for this session");
            return KILN_ERR_UNAVAILABLE;
        }
    }
    *tile = KILN_MAP_TILE_DRAWN;
    if (st) ++st->drawn;
    return KILN_OK;
}

}  // namespace kiln::uivalues::maplayers
