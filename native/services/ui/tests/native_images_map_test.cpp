// SPDX-License-Identifier: MIT
// kiln.map's layers (core/src/services/ui_map_layers_core.cpp) over kiln-ui's real native images (native_images_core.cpp)
// through the internal seam kiln.ui.native_image, as in the game, with native_images_test.cpp's fake device and clock
// (kiln#184). The map-layer tests use a fake seam; this is the one place both real cores meet. MapLayerStats.Tiles counts
// the tiles a layer holds, ready or pending (review-map-184 finding 4: a tile still waiting for upload was pending but
// not counted as a tile). Run by native_images_test.sh (ASan/UBSan).
#define main native_images_suite_main  // the suite's rig, not its main
#include "native_images_test.cpp"
#undef main
#include "../../../core/src/services/ui_map_layers_core.cpp"

namespace {
namespace ml = kiln::uivalues::maplayers;

Rig* rig;
const KilnNativeImageApi seam_api = {
    {sizeof(KilnNativeImageApi), KILN_NATIVE_IMAGE_VERSION},
    +[](KilnOwner o, KilnHandle* out) { return rig->c.pool_create(o, out); },
    +[](KilnHandle p) { return rig->c.pool_destroy(p); },
    +[](KilnHandle p, uint64_t k, uint32_t w, uint32_t h, const uint8_t* px, uint32_t stride, uint32_t* st, uint32_t* why) {
        return rig->c.supply(p, k, w, h, px, stride, st, why);
    },
    +[](KilnHandle p, uint64_t k) { return rig->c.release(p, k); },
    +[](KilnHandle p) { return rig->c.clear(p); },
    +[](KilnHandle p, uint64_t k, const void* w, KilnNativeImageUse* u) { return rig->c.resolve(p, k, w, u); },
    +[](KilnHandle p, uint32_t idle) { return rig->c.set_idle(p, idle); },
    +[](KilnHandle p, KilnNativeImageStatus* s) { return rig->c.status(p, s); }};

struct Map final : ml::Engine {
    bool owner_alive(KilnOwner) override { return true; }
    bool main_thread() override { return true; }
    const KilnNativeImageApi* seam() override { return &seam_api; }
    bool push(uint8_t) override { return true; }
    bool pop() override { return true; }
    bool draw(const void*, const float*, uint32_t, uint64_t, uint64_t, uint64_t) override { return true; }
    bool call(KilnMapLayerDrawFn, const KilnMapLayerFrame*, void*) override { return true; }
    bool release(KilnMapLayerReleaseFn, void*) override { return true; }
    void log(int, const char*) override {}
    void off(const char*) override {}
};

// info's tiles and pending for the layer, and for layer 0 (every layer)
void expect(ml::Layers& layers, KilnHandle h, uint32_t tiles, uint32_t pending, uint32_t all_tiles, uint32_t all_pending,
            const char* when) {
    KilnMapLayerInfo i{}, a{};
    i.size = a.size = sizeof i;
    CHECK(layers.info(h, &i) == KILN_OK && layers.info(0, &a) == KILN_OK);
    std::printf("%s: tiles=%u pending=%u, layer 0 tiles=%u pending=%u (expected %u %u, %u %u)\n", when, i.tiles, i.pending,
                a.tiles, a.pending, tiles, pending, all_tiles, all_pending);
    CHECK(i.tiles == tiles && i.pending == pending && a.tiles == all_tiles && a.pending == all_pending);
}

KilnHandle layer(ml::Layers& layers, const char* name) {
    KilnMapLayerDesc d{};
    d.size = sizeof d;
    d.display_name = {name, static_cast<uint32_t>(std::strlen(name))};
    KilnHandle h = 0;
    CHECK(layers.create(5, &d, +[](const KilnMapLayerFrame*, void*) {}, nullptr, nullptr, &h) == KILN_OK && h);
    return h;
}

void supply(ml::Layers& layers, KilnHandle h, uint64_t key) {
    const auto px = tile(4, 4, 0x11223344);
    uint32_t st = 0, why = 0;
    CHECK(layers.supply(h, layers.generation(h), key, 4, 4, px.data(), uint32_t(px.size()), 0, &st, &why) == KILN_OK &&
          st == KILN_MAP_SUPPLY_ACCEPTED);
}
}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Rig r;
    rig = &r;
    {
        Map e;
        ml::Layers layers(e);
        layers.set_state(ml::State::on, "");
        const KilnHandle roads = layer(layers, "Roads");
        supply(layers, roads, 9);
        expect(layers, roads, 1, 1, 1, 1, "supplied, its copy waiting for upload (no GPU image yet)");
        r.step();
        expect(layers, roads, 1, 1, 1, 1, "uploaded, ready from the next render frame");
        r.step();
        expect(layers, roads, 1, 0, 1, 0, "ready");
        const KilnHandle rivers = layer(layers, "Rivers");
        supply(layers, rivers, 9);
        expect(layers, rivers, 1, 1, 2, 1, "a second layer's tile waiting");
        CHECK(layers.release_tile(roads, 9) == KILN_OK);
        expect(layers, roads, 0, 0, 1, 1, "released: its image retires, no tile");
        r.step(4);
        expect(layers, roads, 0, 0, 1, 0, "the retired image kept for reuse, still no tile");
        CHECK(r.c.free_images() == 1);
    }
    std::printf("native images under map layers: %d checks, %d failures\n", checks.load(), failures.load());
    return failures ? 1 : 0;
}
