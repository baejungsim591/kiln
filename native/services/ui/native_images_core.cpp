// SPDX-License-Identifier: MIT
// gate: binder localRender (kiln.ui.native_image's pure part, native_images_core.h)
// kiln.ui.native_image v1 (kiln#184): pools, keys and the game images Kiln made, over an Engine. No game memory is read
// here; every game call goes through Engine and none is made with mu_ held: the render thread's pump decides under the
// lock, calls ImageRelease, ImageAllocate and Upload outside it and commits under it again; resolve stamps and pins the
// image under the lock, then registers and binds outside it; ui_frame unregisters outside it. A game lock held around
// one of Kiln's hooks therefore never waits on mu_ while mu_ waits on it.
#include "native_images_core.h"

#include <algorithm>

namespace knimg {

Verdict check_supply(uint64_t key, uint32_t width, uint32_t height, uint32_t stride, uint64_t heap_max) {
    Verdict v;
    if (key == 0) {
        v.status = kRefused, v.why = kBadKey;
        return v;
    }
    // a row must fit a 32-bit stride and the tile a 64-bit byte count; the game's image sizes are 32-bit too
    if (width == 0 || height == 0 || width > 0x3fffffffu) {
        v.status = kRefused, v.why = kBadSize;
        return v;
    }
    v.row = uint64_t{width} * 4;
    v.bytes = v.row * height;
    if (stride != 0 && stride < v.row) {
        v.status = kRefused, v.why = kBadStride;
        return v;
    }
    // the largest copy Kiln queues beside the game's own uploads: half the largest upload heap limit seen
    if (heap_max != 0 && v.bytes > heap_max / 2) {
        v.status = kRefused, v.why = kTooLarge;
        return v;
    }
    return v;
}

void Core::say(int level, bool* once, const char* text) {
    if (once) {
        if (*once) return;
        *once = true;
    }
    e_.log(level, text);
}

void Core::update_busy() {
    busy_.store(avail_ && !off_ && (!pools_.empty() || !images_.empty()), std::memory_order_release);
}

void Core::set_available(bool on, const char* why) {
    std::lock_guard lk(mu_);
    avail_ = on;
    if (!on && why && why[0]) std::snprintf(why_, sizeof why_, "%s", why);
    update_busy();
}

bool Core::available() const {
    std::lock_guard lk(mu_);
    return avail_ && !off_;
}

bool Core::off() const {
    std::lock_guard lk(mu_);
    return off_;
}

size_t Core::images() const {
    std::lock_guard lk(mu_);
    return images_.size();
}

size_t Core::free_images() const {
    std::lock_guard lk(mu_);
    return free_.size();
}

uint64_t Core::owner_seen() const {
    std::lock_guard lk(mu_);
    return owner_;
}

bool Core::take_fault(char (&why)[160]) {
    std::lock_guard lk(mu_);
    if (!fault_new_) return false;
    fault_new_ = false;
    std::snprintf(why, sizeof why, "%s", why_);
    return true;
}

// ---- state lists ----

static void unlist(std::vector<uint64_t>& v, uint64_t id) {
    auto it = std::find(v.begin(), v.end(), id);
    if (it != v.end()) {
        *it = v.back();
        v.pop_back();
    }
}

void Core::set_state_locked(uint64_t id, Image& img, St st) {
    switch (img.st) {
    case St::uploaded: unlist(incoming_, id); break;
    case St::retired: unlist(retired_, id); break;
    case St::free_: unlist(free_, id); break;
    case St::unregister: unlist(unregister_, id); break;
    case St::release: unlist(release_, id); break;
    default: break;
    }
    img.st = st;
    switch (st) {
    case St::uploaded: incoming_.push_back(id); break;
    case St::retired: retired_.push_back(id); break;
    case St::free_: free_.push_back(id); break;
    case St::unregister: unregister_.push_back(id); break;
    case St::release: release_.push_back(id); break;
    default: break;
    }
}

void Core::retire_locked(uint64_t image, bool drop) {
    auto it = images_.find(image);
    if (it == images_.end()) return;
    Image& img = it->second;
    img.pool = 0, img.key = 0;
    img.drop = drop;
    set_state_locked(image, img, St::retired);
}

// The clock is past the image's last use and no key holds it: its UI ids go first (UI thread), then the image.
void Core::give_back_locked(uint64_t image) {
    auto it = images_.find(image);
    if (it == images_.end()) return;
    Image& img = it->second;
    img.pool = 0, img.key = 0;
    set_state_locked(image, img, img.ids.empty() ? St::release : St::unregister);
}

bool Core::returning_locked() const { return !retired_.empty() || !unregister_.empty() || !release_.empty(); }

void Core::drop_key_locked(Pool& p, uint64_t key) {
    auto it = p.keys.find(key);
    if (it == p.keys.end()) return;
    Key& k = it->second;
    if (k.image) retire_locked(k.image);
    if (k.incoming) retire_locked(k.incoming);
    if (k.has_copy) {
        queue_.erase(k.copy.order);
        unqueue_bytes_locked(k.copy.px.size());
    }
    // a copy the pump holds now: its commit finds the key gone and retires the image
    p.keys.erase(it);
}

void Core::destroy_pool_locked(KilnHandle pool) {
    auto it = pools_.find(pool);
    if (it == pools_.end()) return;
    std::vector<uint64_t> keys;
    keys.reserve(it->second.keys.size());
    for (const auto& [key, k] : it->second.keys) keys.push_back(key);
    for (uint64_t key : keys) drop_key_locked(it->second, key);
    pools_.erase(it);
}

void Core::unqueue_bytes_locked(uint64_t bytes) { queued_bytes_ = bytes < queued_bytes_ ? queued_bytes_ - bytes : 0; }

void Core::set_oom_locked(uint64_t next) {
    if (!oom_) oom_since_ = next;
    oom_ = true;
}

void Core::forget_images_locked() {
    for (auto& [h, p] : pools_) p.keys.clear();
    queue_.clear();
    queued_bytes_ = 0;
    pressure_ = false;
    images_.clear();
    incoming_.clear(), retired_.clear(), free_.clear(), unregister_.clear(), release_.clear();
    oom_ = false, id_pressure_ = false;
}

void Core::fault_locked(const char* what) {
    if (off_) return;
    off_ = true;
    fault_new_ = true;
    ++epoch_;
    std::snprintf(why_, sizeof why_, "native images are off for this session: a game call faulted (%s)", what);
    // abandoned: no game call touches these again (a leak is better than a second fault)
    forget_images_locked();
    update_busy();
}

// ---- the slots ----

KilnResult Core::pool_create(KilnOwner owner, KilnHandle* out) {
    if (!out) return KILN_ERR_INVALID_ARGUMENT;
    *out = 0;
    if (owner == 0) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lk(mu_);
    if (retiring_.count(owner)) return KILN_ERR_REVOKED;
    const KilnHandle h = ++next_pool_;
    pools_[h].owner = owner;
    update_busy();
    *out = h;
    return KILN_OK;
}

KilnResult Core::pool_destroy(KilnHandle pool) {
    std::lock_guard lk(mu_);
    if (!pools_.count(pool)) return KILN_ERR_NOT_FOUND;
    destroy_pool_locked(pool);
    oom_ = false;
    update_busy();
    return KILN_OK;
}

KilnResult Core::supply(KilnHandle pool, uint64_t key, uint32_t width, uint32_t height, const uint8_t* rgba8, uint32_t stride,
                        uint32_t* status, uint32_t* why) {
    if (!rgba8 || !status || !why) return KILN_ERR_INVALID_ARGUMENT;
    *status = kAccepted, *why = kWhyNone;
    // every answer that needs no pixels comes before the copy
    auto early = [&]() -> bool {
        const Verdict v = check_supply(key, width, height, stride, heap_max_.load(std::memory_order_relaxed));
        if (v.status != kAccepted) {
            *status = v.status, *why = v.why;
            return true;
        }
        if (!avail_ || off_ || world_ == 0) {
            *status = kDeferred, *why = kNotReady;
            return true;
        }
        if (pools_.at(pool).keys.count(key)) return true;  // immutable: held already, Accepted, nothing changes
        if (oom_) {
            *status = kDeferred, *why = kOutOfMemory;
            return true;
        }
        const uint64_t budget = pending_budget(heap_max_.load(std::memory_order_relaxed));
        if (budget && queued_bytes_ && queued_bytes_ + v.bytes > budget) {
            *status = kDeferred, *why = kBusy;
            return true;
        }
        return false;
    };
    {
        std::lock_guard lk(mu_);
        if (!pools_.count(pool)) return KILN_ERR_NOT_FOUND;
        if (early()) return KILN_OK;
    }
    // the copy, outside the lock: packed rows, no pointer kept
    Copy c;
    c.w = width, c.h = height;
    const size_t row = size_t{width} * 4;
    const size_t step = stride ? stride : row;
    try {
        c.px.resize(row * height);
    } catch (...) {  // Kiln's own memory: the tile cannot be held now
        *status = kDeferred, *why = kOutOfMemory;
        return KILN_OK;
    }
    for (uint32_t y = 0; y < height; ++y) std::memcpy(c.px.data() + y * row, rgba8 + y * step, row);

    std::lock_guard lk(mu_);
    auto pit = pools_.find(pool);
    if (pit == pools_.end()) {  // destroyed while the rows were copied
        *status = kRefused, *why = kLayerRemoved;
        return KILN_OK;
    }
    if (early()) return KILN_OK;  // the world, a fault or another supply of the key came meanwhile
    Key& k = pit->second.keys[key];
    k.gen = ++next_gen_;
    c.order = ++next_order_;
    queued_bytes_ += c.px.size();
    k.copy = std::move(c);
    k.has_copy = true;
    queue_[k.copy.order] = {pool, key};
    update_busy();
    return KILN_OK;
}

KilnResult Core::release(KilnHandle pool, uint64_t key) {
    std::lock_guard lk(mu_);
    auto it = pools_.find(pool);
    if (it == pools_.end()) return KILN_ERR_NOT_FOUND;
    if (it->second.keys.count(key)) {
        drop_key_locked(it->second, key);
        oom_ = false;  // the pump says again if it still cannot make an image
    }
    return KILN_OK;
}

KilnResult Core::clear(KilnHandle pool) {
    std::lock_guard lk(mu_);
    auto it = pools_.find(pool);
    if (it == pools_.end()) return KILN_ERR_NOT_FOUND;
    std::vector<uint64_t> keys;
    for (const auto& [key, k] : it->second.keys) keys.push_back(key);
    for (uint64_t key : keys) drop_key_locked(it->second, key);
    if (!keys.empty()) oom_ = false;
    return KILN_OK;
}

KilnResult Core::set_idle(KilnHandle pool, uint32_t idle) {
    std::lock_guard lk(mu_);
    auto it = pools_.find(pool);
    if (it == pools_.end()) return KILN_ERR_NOT_FOUND;
    it->second.idle = idle != 0;
    return KILN_OK;
}

KilnResult Core::status(KilnHandle pool, KilnNativeImageStatus* caller) {
    if (!caller || caller->size < KILN_NATIVE_IMAGE_STATUS_V1_SIZE) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lk(mu_);
    const Pool* only = nullptr;
    if (pool) {
        auto it = pools_.find(pool);
        if (it == pools_.end()) return KILN_ERR_NOT_FOUND;
        only = &it->second;
    }
    // the largest record that fits the caller's: a v1 caller gets 208 bytes and nothing past them
    KilnNativeImageStatus st{};
    KilnNativeImageStatus* const out = &st;
    out->size = caller->size >= sizeof st ? uint32_t(sizeof st) : KILN_NATIVE_IMAGE_STATUS_V1_SIZE;
    out->available = avail_ && !off_ ? 1u : 0u;
    if (!out->available) std::snprintf(out->reason, sizeof out->reason, "%s", why_);
    out->upload_bytes_last_frame = upload_bytes_last_;
    auto count_pool = [&](const Pool& p) {
        for (const auto& [key, k] : p.keys) {
            if (k.has_copy || k.uploading || k.incoming || k.image) ++out->tiles;  // held: queued, uploading, uploaded, READY
            if (k.has_copy || k.uploading || k.incoming) ++out->pending;
            if (only) {
                for (uint64_t id : {k.image, k.incoming}) {
                    auto it = id ? images_.find(id) : images_.end();
                    if (it == images_.end()) continue;
                    ++out->images;
                    out->gpu_bytes += it->second.bytes();
                }
            }
        }
    };
    if (only) {
        count_pool(*only);
        out->uploaded = only->uploaded;
        out->evicted = only->evicted;
    } else {
        for (const auto& [h, p] : pools_) count_pool(p);
        out->images = uint32_t(images_.size());
        for (const auto& [id, img] : images_) out->gpu_bytes += img.bytes();
        out->uploaded = uploaded_;
        out->evicted = evicted_;
    }
    std::memcpy(caller, &st, st.size);
    return KILN_OK;
}

KilnResult Core::resolve(KilnHandle pool, uint64_t key, const void* widget, KilnNativeImageUse* out) {
    if (!out || out->size < sizeof(KilnNativeImageUse) || !widget) return KILN_ERR_INVALID_ARGUMENT;
    uint64_t image = 0;
    ImageRef ref;
    uintptr_t registry = 0;
    uint32_t id = 0, w = 0, h = 0;
    {
        std::lock_guard lk(mu_);
        auto pit = pools_.find(pool);
        if (pit == pools_.end()) return KILN_ERR_NOT_FOUND;
        out->state = KILN_NIMG_MISSING, out->ui_id = 0, out->width = 0, out->height = 0, out->epoch = epoch_;
        ui_thread_ = std::this_thread::get_id();
        ui_thread_known_ = true;
        if (!avail_ || off_ || key == 0) return KILN_OK;
        auto kit = pit->second.keys.find(key);
        if (kit == pit->second.keys.end()) return KILN_OK;
        Key& k = kit->second;
        uint64_t next = 0, completed = 0;
        const bool clock = e_.clock(&next, &completed);
        if (!k.image) {
            if (k.has_copy || k.uploading || k.incoming) {
                out->state = KILN_NIMG_PENDING;
                k.wanted = clock ? next : 1;
            }
            return KILN_OK;
        }
        out->state = KILN_NIMG_PENDING;  // from here on the key has an image
        if (!clock) return KILN_OK;      // no stamp, no draw
        const Call rc = e_.registry(widget, &registry);
        if (rc == Call::faulted) {
            fault_locked("reading the widget's UI image registry");
            out->state = KILN_NIMG_MISSING;
            out->epoch = epoch_;
            return KILN_OK;
        }
        if (rc != Call::ok || !registry) return KILN_OK;  // not a drawing UI context: nothing can draw here
        auto iit = images_.find(k.image);
        if (iit == images_.end()) return KILN_OK;
        Image& img = iit->second;
        for (const auto& [r, i] : img.ids)
            if (r == registry) id = i;
        // the stamp and the pin before the lock goes: the pump neither reuses nor gives the image back meanwhile
        img.last_use = std::max(img.last_use, next + kUiLead);
        ++img.pins;
        image = k.image, ref = img.ref, w = img.w, h = img.h;
    }
    Call reg = Call::ok, bind = Call::ok;
    const bool fresh = id == 0;
    if (fresh) reg = e_.register_image(registry, ref, w, h, &id);
    if (reg == Call::ok && id) bind = e_.bind(registry, id, ref);

    std::lock_guard lk(mu_);
    out->epoch = epoch_;  // it may have moved while the game calls ran (a renderer change, a fault)
    auto iit = images_.find(image);
    if (iit != images_.end()) {
        // the render thread may have moved the clock on between the stamp and the bind (the game calls ran outside the
        // lock): the draw lands after the newer next, so the stamp follows it before the pin goes
        uint64_t next = 0, completed = 0;
        if (e_.clock(&next, &completed)) iit->second.last_use = std::max(iit->second.last_use, next + kUiLead);
        --iit->second.pins;
        if (fresh && reg == Call::ok && id) iit->second.ids.emplace_back(registry, id);
    }
    if (reg == Call::faulted || bind == Call::faulted) {
        fault_locked(reg == Call::faulted ? "registering an image in the UI image registry (ui/UiImageRegister)"
                                          : "binding an image's UI id (ui/BindImage)");
        out->state = KILN_NIMG_MISSING;
        out->epoch = epoch_;  // moved by the fault
        return KILN_OK;
    }
    if (reg != Call::ok || !id) {
        id_pressure_ = true;
        say(KILN_LOG_WARN, &id_said_,
            "kiln.ui.native_image: the game's UI image registry is full: an image waits for a free id (the least recently "
            "drawn image makes room)");
        out->state = KILN_NIMG_PENDING;
        return KILN_OK;
    }
    if (iit == images_.end() || off_) {  // forgotten meanwhile (the renderer changed, a fault)
        out->state = KILN_NIMG_MISSING;
        return KILN_OK;
    }
    if (bind != Call::ok) {
        out->state = KILN_NIMG_PENDING;
        return KILN_OK;
    }
    out->state = KILN_NIMG_READY;
    out->ui_id = id;
    out->width = w, out->height = h;
    return KILN_OK;
}

// ---- events (no game call) ----

void Core::owner_retiring(KilnOwner owner) {
    std::lock_guard lk(mu_);
    retiring_.insert(owner);
    std::vector<KilnHandle> gone;
    for (const auto& [h, p] : pools_)
        if (p.owner == owner) gone.push_back(h);
    for (KilnHandle h : gone) destroy_pool_locked(h);
    if (!gone.empty()) oom_ = false;
    update_busy();
}

void Core::world(uint64_t session) {
    std::lock_guard lk(mu_);
    if (session == world_) return;
    world_ = session;
    ++epoch_;
    for (auto& [h, p] : pools_) {
        std::vector<uint64_t> keys;
        for (const auto& [key, k] : p.keys) keys.push_back(key);
        for (uint64_t key : keys) drop_key_locked(p, key);
    }
    oom_ = false, id_pressure_ = false;
    update_busy();
}

void Core::registry_destroyed(uintptr_t registry) {
    std::lock_guard lk(mu_);
    ++epoch_;
    for (auto& [id, img] : images_) {
        auto& v = img.ids;
        v.erase(std::remove_if(v.begin(), v.end(), [&](const auto& p) { return p.first == registry; }), v.end());
        if (img.st == St::unregister && v.empty()) set_state_locked(id, img, St::release);
    }
}

// ---- the render thread ----

void Core::promote_locked(uint64_t next) {
    const std::vector<uint64_t> list = incoming_;
    for (uint64_t id : list) {
        Image& img = images_.at(id);
        if (next <= img.uploaded_at) continue;  // its copy runs in this render frame: READY from the next one
        auto pit = pools_.find(img.pool);
        Key* k = nullptr;
        if (pit != pools_.end()) {
            auto kit = pit->second.keys.find(img.key);
            if (kit != pit->second.keys.end() && kit->second.incoming == id) k = &kit->second;
        }
        if (!k) {
            retire_locked(id);
            continue;
        }
        const uint64_t old = k->image;
        k->image = id;
        k->incoming = 0;
        // a UI frame may draw it from now on: counted as a use, so a fresh image is never the first victim
        img.last_use = std::max(img.last_use, next + kUiLead);
        set_state_locked(id, img, St::ready);
        if (old) retire_locked(old);
    }
}

void Core::retire_done_locked(uint64_t next, uint64_t completed) {
    const std::vector<uint64_t> retired = retired_;
    for (uint64_t id : retired) {
        Image& img = images_.at(id);
        if (img.pins || completed < img.last_use) continue;
        if (img.drop) {
            give_back_locked(id);
        } else {
            img.free_since = next;
            set_state_locked(id, img, St::free_);
        }
    }
    const std::vector<uint64_t> kept = free_;
    for (uint64_t id : kept)
        if (next >= images_.at(id).free_since + kFreeFrames) give_back_locked(id);
}

// The least recently drawn READY image the GPU is done with, idle pools first; never one a frame in flight (or the UI
// frame being built) draws. need_ids: only one holding a UI id (the registry is what is full).
uint64_t Core::victim_locked(uint64_t completed, bool need_ids) const {
    uint64_t best = 0;
    bool best_idle = false;
    uint64_t best_use = 0;
    for (const auto& [id, img] : images_) {
        if (img.st != St::ready || img.pins || completed < img.last_use || img.owner != owner_) continue;
        if (need_ids && img.ids.empty()) continue;
        auto pit = pools_.find(img.pool);
        const bool idle = pit != pools_.end() && pit->second.idle;
        const bool better = !best || (idle && !best_idle) ||
                            (idle == best_idle && (img.last_use < best_use || (img.last_use == best_use && id < best)));
        if (better) best = id, best_idle = idle, best_use = img.last_use;
    }
    return best;
}

// The victim's key loses its image (MISSING, or PENDING when a newer copy is on its way).
void Core::evict_locked(uint64_t victim) {
    Image& img = images_.at(victim);
    auto pit = pools_.find(img.pool);
    if (pit != pools_.end()) {
        Pool& p = pit->second;
        auto kit = p.keys.find(img.key);
        if (kit != p.keys.end() && kit->second.image == victim) {
            Key& k = kit->second;
            k.image = 0;
            if (!k.has_copy && !k.uploading && !k.incoming) p.keys.erase(kit);
        }
        ++p.evicted;
    }
    ++evicted_;
    img.pool = 0, img.key = 0;
}

uint64_t Core::take_free_locked(uint32_t w, uint32_t h) {
    for (uint64_t id : free_) {
        Image& img = images_.at(id);
        if (img.w == w && img.h == h && img.owner == owner_) {
            set_state_locked(id, img, St::uploading);
            return id;
        }
    }
    return 0;
}

bool Core::key_live_locked(const Job& j, Pool** p, Key** k) {
    auto pit = pools_.find(j.pool);
    if (pit == pools_.end()) return false;
    auto kit = pit->second.keys.find(j.key);
    if (kit == pit->second.keys.end() || kit->second.gen != j.gen) return false;
    *p = &pit->second;
    *k = &kit->second;
    return true;
}

// A copy that found no image yet goes back in its place in the queue.
void Core::requeue_locked(Job& j) {
    Pool* p = nullptr;
    Key* k = nullptr;
    if (!key_live_locked(j, &p, &k)) return;
    k->uploading = false;
    if (k->has_copy) return;
    queued_bytes_ += j.copy.px.size();
    k->copy = std::move(j.copy);
    k->has_copy = true;
    queue_[k->copy.order] = {j.pool, j.key};
}

void Core::drop_copy_locked(Job& j) {
    Pool* p = nullptr;
    Key* k = nullptr;
    if (!key_live_locked(j, &p, &k)) return;
    k->uploading = false;
    if (!k->image && !k->incoming && !k->has_copy) p->keys.erase(j.key);
}

void Core::commit_locked(std::vector<Job>& jobs, uint64_t next, uint64_t completed, std::vector<Job>* again) {
    bool alloc_ok = false;
    std::vector<Job*> failed;  // ImageAllocate made no image for these
    for (Job& j : jobs) {
        unqueue_bytes_locked(j.copy.px.size());  // a copy that waits again is counted again (requeue_locked)
        if (j.allocated) {
            j.image = ++next_image_;
            Image& img = images_[j.image];
            img.ref = j.ref, img.owner = owner_, img.w = j.copy.w, img.h = j.copy.h;
            img.st = St::uploading;
            alloc_ok = true;
        }
        if (!j.image) {
            if (j.no_image) failed.push_back(&j);
            else requeue_locked(j);
            continue;
        }
        auto iit = images_.find(j.image);
        if (iit == images_.end()) continue;  // forgotten meanwhile
        Image& img = iit->second;
        img.last_use = std::max(img.last_use, next);  // the game's copy into it runs in this render frame
        if (!j.mapped) {
            // the game queued its copy with no buffer (RE.md 8): the image holds nothing Kiln wrote. The key goes back
            // to MISSING, so the layer's draw reports Missing and the tile is supplied again.
            say(KILN_LOG_WARN, &mapping_said_,
                "kiln.ui.native_image: the game's Upload gave no mapped memory (its upload memory ran out): the tile "
                "went back to Missing and is supplied again by its layer");
            drop_copy_locked(j);
            retire_locked(j.image);
            continue;
        }
        Pool* p = nullptr;
        Key* k = nullptr;
        const bool live = key_live_locked(j, &p, &k);
        upload_bytes_last_ += img.bytes();
        ++uploaded_;
        if (!live) {
            retire_locked(j.image);
            continue;
        }
        k->uploading = false;
        k->wanted = 0;
        ++p->uploaded;
        if (k->incoming) retire_locked(k->incoming);
        k->incoming = j.image;
        img.pool = j.pool, img.key = j.key;
        img.uploaded_at = next;
        set_state_locked(j.image, img, St::uploaded);
    }
    if (alloc_ok) oom_ = false, pressure_ = false;
    if (failed.empty()) return;
    pressure_ = true;
    // ImageAllocate failed: kept free images go back, images already on their way back are waited for, or the least
    // recently drawn image goes; with none of these the copies fail (MISSING) and supplies defer for a while
    if (!free_.empty() || returning_locked()) {
        const std::vector<uint64_t> kept = free_;
        for (uint64_t id : kept) give_back_locked(id);
        for (Job* j : failed) requeue_locked(*j);
        return;
    }
    const uint64_t victim = victim_locked(completed, false);
    if (!victim) {
        set_oom_locked(next);
        say(KILN_LOG_WARN, &oom_said_,
            "kiln.ui.native_image: the game cannot make another image and no native image can go now: the tiles went "
            "back to Missing and supplies are deferred until one can");
        for (Job* j : failed) drop_copy_locked(*j);
        return;
    }
    Image& v = images_.at(victim);
    evict_locked(victim);
    Job& first = *failed.front();
    Pool* p = nullptr;
    Key* k = nullptr;
    if (again && v.w == first.copy.w && v.h == first.copy.h && key_live_locked(first, &p, &k)) {
        // same size: reused in place, uploaded in this render frame still
        set_state_locked(victim, v, St::uploading);
        Job j;
        j.image = victim, j.ref = v.ref;
        j.pool = first.pool, j.key = first.key, j.gen = first.gen;
        queued_bytes_ += first.copy.px.size();
        j.copy = std::move(first.copy);
        again->push_back(std::move(j));
        for (size_t i = 1; i < failed.size(); ++i) requeue_locked(*failed[i]);
        return;
    }
    v.drop = true;
    give_back_locked(victim);  // another size: freed, the allocation is tried again once it is back
    for (Job* j : failed) requeue_locked(*j);
}

void Core::pump(const Frame& f) {
    std::vector<Job> jobs;
    std::vector<ImageRef> releases;
    uint64_t next = 0, completed = 0;
    uintptr_t owner = 0;
    {
        std::lock_guard lk(mu_);
        if (off_ || !avail_ || (pools_.empty() && images_.empty())) return;
        if (!e_.clock(&next, &completed) || !f.owner) return;
        if (owner_ && f.owner != owner_) {
            // the images belong to a render-graph owner that is gone: nothing may be called on them
            forget_images_locked();
            ++epoch_;
            say(KILN_LOG_INFO, &renderer_said_,
                "kiln.ui.native_image: the game's render-graph owner changed (the renderer was rebuilt): every native "
                "image is dropped and supplied again by its layer");
        }
        owner_ = owner = f.owner;
        if (f.heap_limit > heap_max_.load(std::memory_order_relaxed)) heap_max_.store(f.heap_limit, std::memory_order_relaxed);
        upload_bytes_last_ = 0;

        promote_locked(next);
        retire_done_locked(next, completed);
        for (uint64_t id : release_) releases.push_back(images_.at(id).ref);
        for (uint64_t id : release_) images_.erase(id);
        release_.clear();
        // out of images: supplies are taken again once room may be there
        if (oom_ && (!releases.empty() || !free_.empty() || returning_locked() || next >= oom_since_ + kRetryFrames ||
                     victim_locked(completed, false)))
            oom_ = false;
        if (id_pressure_) {
            if (const uint64_t v = victim_locked(completed, true)) {
                evict_locked(v);
                images_.at(v).drop = true;
                give_back_locked(v);
                id_pressure_ = false;
            }
        }

        // the copies: the ones a UI frame asked for just now first, then the oldest; a quarter of the upload heap a
        // frame, at least one copy up to half of it (the game's own uploads share the heap)
        const uint64_t budget = f.heap_limit / 4, cap = f.heap_limit / 2;
        if (f.heap_limit && !queue_.empty()) {
            std::vector<std::pair<KilnHandle, uint64_t>> order;
            order.reserve(queue_.size());
            for (int pass = 0; pass < 2; ++pass)
                for (const auto& [o, pk] : queue_) {
                    auto pit = pools_.find(pk.first);
                    if (pit == pools_.end()) continue;
                    auto kit = pit->second.keys.find(pk.second);
                    if (kit == pit->second.keys.end() || !kit->second.has_copy) continue;
                    const uint64_t wanted = kit->second.wanted;
                    const bool want = wanted && wanted + 2 >= next;  // asked for by a UI frame just now
                    if (want == (pass == 0)) order.push_back(pk);
                }
            // the game made no image last time and Kiln's are on their way back: no allocation until they are
            const bool hold = pressure_ && returning_locked();
            uint64_t spent = 0;
            for (const auto& [ph, key] : order) {
                Pool& p = pools_.at(ph);
                Key& k = p.keys.at(key);
                const uint64_t bytes = uint64_t{k.copy.w} * k.copy.h * 4;
                if (bytes > cap) {  // supplied before any heap limit was read: it can never go up
                    queue_.erase(k.copy.order);
                    unqueue_bytes_locked(k.copy.px.size());
                    k.copy = {};
                    k.has_copy = false;
                    if (!k.image && !k.incoming && !k.uploading) p.keys.erase(key);
                    say(KILN_LOG_WARN, &too_large_said_,
                        "kiln.ui.native_image: a tile is too large for the game's upload memory and was dropped (later "
                        "supplies of that size are refused as too large)");
                    continue;
                }
                if (spent && spent + bytes > budget) break;
                if (k.uploading) continue;  // one copy per key in flight
                Job j;
                j.image = take_free_locked(k.copy.w, k.copy.h);
                if (!j.image && hold) continue;
                if (j.image) j.ref = images_.at(j.image).ref;
                j.pool = ph, j.key = key, j.gen = k.gen;
                queue_.erase(k.copy.order);
                j.copy = std::move(k.copy);
                k.copy = {};
                k.has_copy = false;
                k.uploading = true;
                jobs.push_back(std::move(j));
                spent += bytes;
            }
        }
        update_busy();
    }

    // the game calls, outside the lock: the releases (memory first), then each copy's image and upload
    const char* fault = nullptr;
    for (ImageRef& r : releases)
        if (e_.release(owner, &r) == Call::faulted) {
            fault = "giving an image back (preview/ImageRelease)";
            break;
        }
    if (fault) {
        std::lock_guard lk(mu_);
        fault_locked(fault);
        return;
    }
    for (int round = 0; round < 2 && !jobs.empty(); ++round) {
        bool alloc_failed = false;
        for (Job& j : jobs) {
            if (fault) break;
            if (!j.image) {
                if (alloc_failed) {
                    j.no_image = true;
                    continue;
                }
                const Call c = e_.allocate(owner, j.copy.w, j.copy.h, &j.ref);
                if (c == Call::faulted) {
                    fault = "making an image (preview/ImageAllocate)";
                    break;
                }
                if (c != Call::ok) {
                    alloc_failed = j.no_image = true;
                    continue;
                }
                j.allocated = true;
            }
            Mapped m;
            const Call c = e_.upload(owner, j.ref, &m);
            if (c == Call::faulted) {
                fault = "the image upload (ui/ImageUpload)";
                break;
            }
            const uint64_t row = uint64_t{j.copy.w} * 4;
            if (c == Call::ok && m.data && m.pitch >= row && m.bytes >= m.pitch * (j.copy.h - 1) + row) {
                for (uint32_t y = 0; y < j.copy.h; ++y) std::memcpy(m.data + y * m.pitch, j.copy.px.data() + y * row, row);
                j.mapped = true;
            }
        }
        std::vector<Job> again;
        std::lock_guard lk(mu_);
        if (fault) {
            fault_locked(fault);
            return;
        }
        commit_locked(jobs, next, completed, round == 0 ? &again : nullptr);
        update_busy();
        jobs = std::move(again);
    }
}

// ---- the UI thread, after the game's UI frame ----

void Core::ui_frame() {
    if (!busy()) return;
    std::vector<std::pair<uint64_t, std::vector<std::pair<uintptr_t, uint32_t>>>> work;
    {
        std::lock_guard lk(mu_);
        if (off_ || !ui_thread_known_ || std::this_thread::get_id() != ui_thread_ || unregister_.empty()) return;
        for (uint64_t id : unregister_) work.emplace_back(id, images_.at(id).ids);
    }
    // no key holds these images and the clock is past their last use: no UI frame draws their ids
    const char* fault = nullptr;
    size_t done = 0;
    for (; done < work.size() && !fault; ++done)
        for (const auto& [registry, id] : work[done].second)
            if (e_.unregister(registry, id) == Call::faulted) {
                fault = "taking an image's UI id back (ui/UiImageUnregister)";
                break;
            }
    std::lock_guard lk(mu_);
    if (fault) {
        fault_locked(fault);
        return;
    }
    for (const auto& [id, ids] : work) {
        auto it = images_.find(id);
        if (it == images_.end() || it->second.st != St::unregister) continue;
        it->second.ids.clear();
        set_state_locked(id, it->second, St::release);
    }
}

}  // namespace knimg
