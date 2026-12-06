// SPDX-License-Identifier: MIT
#pragma once

// A discovered EMF mod's switch before its ini is read (mods.cpp scan_folder_mod); pure, for the host tests.
namespace kemf::mod_switch {

struct Start {
    bool enabled_default;  // the ini's `enabled` while it has none: settings_load_mod seeds the ini with it
    bool off_in_profile;   // the profile entry is switched off: the mod stays off whatever the ini says
};

// profile: -1 a folder of emf/mods (no profile entry), 0 a profile entry switched off, 1 one switched on.
// manifest: mod.json's "enabled" (true without it).
// A profile entry is the player's own switch, on or off: mod.json's "enabled": false is no default for it, and its off
// is not seeded into the ini either. Either would write enabled=0 there at a start, and the mod would stay off after the
// launcher switches it on (Beastmaster, Nexus 412, 12-06). An enabled=0 the ini already has still wins.
constexpr Start at_scan(int profile, bool manifest) {
    return {profile >= 0 ? true : manifest, profile == 0};
}

}  // namespace kemf::mod_switch
