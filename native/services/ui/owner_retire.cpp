// SPDX-License-Identifier: MIT
// bugs-1206: kiln-ui's owner-retiring observer (ui.h "owner_retire.cpp"). A revoked owner's frame callbacks, key,
// window-input, pointer-press and owning subscriptions, screen and UI-tick subscriptions, menu entries, render-frame demand,
// outlines and open wheel go when the core revokes it, as kiln.render's textures, face batches and character previews
// already do (render_texture.cpp, faces.cpp, character_preview.cpp): the owner-retiring path of kiln.hooks.
#include "services/kiln_hooks.h"
#include "ui.h"

namespace kui {

void KILN_CALL owner_retiring(KilnOwner retiring, void*) {
    if (!retiring) return;
    {
        GoneOwners& g = gone_owners();
        std::lock_guard lk(g.mu);
        if (!g.owners.insert(retiring).second) return;  // told once (the core tells each observer once anyway)
    }
    frame_owner_retired(retiring);
    keys_owner_retired(retiring);
    input_owner_retired(retiring);
    own_owner_retired(retiring);
    game_owner_retired(retiring);
    render_owner_retired(retiring);
    wheel_owner_retired(retiring);
    outline_clear(retiring);  // kiln.render's outlines (the Gate learns of the owner's end itself)
}

void owner_retire_attach(const KilnApi* api, KilnOwner owner) {
    if (!api || !api->service) return;
    const auto* hooks = static_cast<const KilnHooksApi*>(api->service(KilnStr{KILN_HOOKS_SERVICE, sizeof(KILN_HOOKS_SERVICE) - 1}, 2));
    KilnHandle h = 0;
    if (hooks && hooks->header.size >= offsetof(KilnHooksApi, subscribe_owner_retiring) + sizeof(hooks->subscribe_owner_retiring) &&
        hooks->subscribe_owner_retiring && hooks->subscribe_owner_retiring(owner, &owner_retiring, nullptr, &h) == KILN_OK)
        return;
    logf(KILN_LOG_WARN, "ui: kiln.hooks owner cleanup is missing: a revoked owner's kiln.ui callbacks stay until it unsubscribes");
}

}  // namespace kui
