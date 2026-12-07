#!/usr/bin/env bash
# Host tests of projection, the radial wheel's geometry and rules, the main-menu page, the render service, callback
# lifetime and signature guards: no game, GPU or Wine.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${KILN_OUT:=$here/../../../build}"
export KILN_OUT
out=$KILN_OUT/ui-host-test
mkdir -p "$out"
bash "$here/run-window-constraints.sh"
# window_state and the ImGui behaviour window docking relies on (GitHub issue 149)
bash "$here/run-window-state.sh"
# is_window_hovered, the answer the scroll rail asks at a press (0.2.0-dev.32.28)
bash "$here/run-window-hover.sh"
# Kiln's graphics tools: the frame cap's pacing, kiln.json "graphics", the DLSS render size, when they step aside, NGX's
# parameter slots (frame_pacer.h, graphics_settings.h, graphics_aside.h, ngx_param.h): plain logic
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../third_party" "$here/graphics_test.cpp" -o "$out/graphics_test"
"$out/graphics_test" "$out"
# the upscaler swap (phase B): kiln.json "upscaler", the game's FSR description and Kiln's render command, history,
# contexts, the status, AMD FSR's device needs and dispatch mapping, FSR 4's sets, the output check's verdict and schedule
# (upscale_logic.h, upscale_amd_map.h, upscale_probe_logic.h): plain logic
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -DVK_NO_PROTOTYPES '-D__declspec(x)=' -I"$here/../../../third_party" \
    -I"$here/../../../third_party/imgui/vulkan-headers/include" -I"$here/../../../third_party/ffx" -I"$here/../../../core/abi" \
    "$here/upscale_test.cpp" -o "$out/upscale_test"
"$out/upscale_test" "$out"
# phase B's upscaler swap (0.2.0-dev.29.18): the game's vendor pins against the launcher's manifest; the vendor files'
# check and its SHA-256 (also over the real files when KILN_VENDOR_FILES names their folder, dev29/vendor-files); the
# merge of a backend's Vulkan needs into the game's create infos; the XeSS backend against a fake libxess
python3 -I "$here/../../../../tools/release/vendor_pins_header.py" --check
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../third_party" "$here/vendor_file_test.cpp" -o "$out/vendor_file_test"
"$out/vendor_file_test" "$out" ${KILN_VENDOR_FILES:+"$KILN_VENDOR_FILES"}
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -DVK_NO_PROTOTYPES '-D__declspec(x)=' -I"$here/../../../third_party/imgui/vulkan-headers/include" \
    -I"$here/../../../third_party" -I"$here/../../../third_party/ffx" "$here/device_merge_test.cpp" -o "$out/device_merge_test"
"$out/device_merge_test"
if [[ -f $here/xess_test.cpp ]]; then  # the XeSS backend's test (dev29/upscale-b2)
    g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../third_party/imgui/vulkan-headers/include" -I"$here/../../../third_party" \
        "$here/xess_test.cpp" -o "$out/xess_test"
    "$out/xess_test"
fi
# Vulkan OOM: real ImGui backend over a fake driver, budget preflight and clean failure; no game or GPU.
bash "$here/vk_oom_test.sh"
# the overlay's image budget: the descriptor pool holds every image Kiln lets exist, uploads spread over frames (image_budget.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/image_budget_test.cpp" -o "$out/image_budget_test"
"$out/image_budget_test" "$here/../vk.cpp"
# an image's opaque bounds (trimmed item icons), their UVs and fitting a source in a box (image_rect.h): plain logic
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/image_rect_test.cpp" -o "$out/image_rect_test"
"$out/image_rect_test"
# kiln.render's outlines (outline_core.h): a fake renderer and instances, several mods, the game's highlight, a despawn,
# an unload, a world change, the colour groups, the palette, kiln.json ui.outlines
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../third_party" -I"$here/../../../core/abi" \
    "$here/outline_test.cpp" -o "$out/outline_test"
"$out/outline_test"
# kiln.preview's pure lifetime core and NULL-backend service: Linux host only, no game/GPU/Wine.
vkh=$here/../../../third_party/imgui/vulkan-headers/include
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined '-D__declspec(x)=' -I"$here/../../../core/abi" -I"$here/stubs" \
    -I"$vkh" "$here/character_preview_test.cpp" -o "$out/character_preview_test"
"$out/character_preview_test"
# kiln.preview's engine backend (kiln#167 steps 2c and 3): the instance, its two targets, fences, teardown and faults over
# a fake engine; the overlay's textures over a fake bridge; ui.character_preview's truth table; and the service's
# recording hooks over fake game memory with the real external-texture registry (vk_bridge_fake.h). Linux host only, no
# game/GPU/Wine.
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined '-D__declspec(x)=' -I"$here/../../../core/abi" -I"$here/stubs" \
    -I"$vkh" "$here/character_preview_backend_test.cpp" -o "$out/character_preview_backend_test"
"$out/character_preview_backend_test"
# the overlay's external images (vk_external.h, kiln#167 step 3): register/release, last use, completion, drain before
# release, another device, the budget, swapchain recreation and device loss, over a fake Vulkan; again under TSan (the
# recording thread polls what the present thread submits)
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -I"$vkh" "$here/vk_external_test.cpp" -o "$out/vk_external_test"
"$out/vk_external_test"
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=thread -I"$vkh" "$here/vk_external_test.cpp" -o "$out/vk_external_tsan_test"
"$out/vk_external_tsan_test"
# kiln.render v6's render textures (render_texture_core.h): limits, refusals, the capture budget, the ends, read-back
bash "$here/render_texture_test.sh"
# kiln.render v7's world faces (faces_core.h): arguments, limits, the ends, batching and the frame budget, culling, the
# depth math the shaders mirror, the depth tap's command and layout checks, the capability rows
bash "$here/faces_test.sh"
# kiln.render v8's GPU frame clock (gpu_frames_core.h, gpu_frames.cpp): the layout checks, a sample over a fake graphics
# device (the reads' order, every refusal, the counters moving under a reader), the capability row, the service
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined '-D__declspec(x)=' -I"$here/../../../core/abi" -I"$here/stubs" \
    "$here/gpu_frames_test.cpp" -o "$out/gpu_frames_test"
"$out/gpu_frames_test"
# kiln.ui.native_image (native_images_core.h, kiln#184; Kiln-internal): the core under ASan/UBSan and TSan, then its game
# sites on the measured client copies (read as files, never launched; the shape only without them)
bash "$here/native_images_test.sh"
PYTHONDONTWRITEBYTECODE=1 python3 -I "$here/native_images_sigdb_test.py"
# Game text styles: pure byte-fixture decode, UTF-8 casing, tracking, scaling and ordered draw passes.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../core/abi" \
    "$here/text_style_test.cpp" -o "$out/text_style_test"
"$out/text_style_test"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/render_math_test.cpp" -o "$out/render_math_test"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/wheel_math_test.cpp" -o "$out/wheel_math_test"
"$out/wheel_math_test"
"$out/render_math_test"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/overlay_guard_test.cpp" -o "$out/overlay_guard_test"
"$out/overlay_guard_test"
# the crash guard's runtime (overlay_guard.cpp) over host stand-ins for its Windows calls, one game start per process:
# the record a guarded start writes, what a normal exit writes, nothing written after it (guard_host/windows.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/guard_host" -I"$here/../../../core/abi" \
    -I"$here/../../../third_party" "$here/overlay_guard_host_test.cpp" -o "$out/overlay_guard_host_test"
"$out/overlay_guard_host_test"
# the overlay's mode, and the player's kiln.json ui.overlay switch (overlay_mode.h, overlay_setting.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../third_party" "$here/overlay_mode_test.cpp" -o "$out/overlay_mode_test"
"$out/overlay_mode_test"
# the fog shader patch (kiln#203; fog_patch.h): the SPIR-V matcher and rewriter on the fixture stand-in for the game's populate
# pass, its refusals, Kiln's own modules, truncations and mutations, the scale it computes; spirv-val on the patched fixture
bash "$here/fog_patch_test.sh"
# the fog patch's Vulkan hooks (fog_shader.cpp) over a fake driver: the patched module and pipeline, the fallbacks when the driver
# refuses either, the crash marker and the off list, the switches (fog_shader_test.cpp)
bash "$here/fog_shader_test.sh"
# the same patcher on every shader module of the installed game (read only, through tools/kfc): exactly one is patched, the
# fog volume's populate pass, and it validates (fog_patch_game_test.py; skipped without KILN_GAME). fog_patch_gpu.py compiles it
# and dispatches the fixture on a GPU (skipped without a Vulkan device; run by hand, this suite takes no GPU)
if [[ -n ${KILN_GAME:-} ]]; then
    PYTHONDONTWRITEBYTECODE=1 KILN_OUT=$KILN_OUT python3 -I "$here/fog_patch_game_test.py"
else
    echo "SKIP fog patch on the game's shaders: supply KILN_GAME (a game folder, read only)"
fi
# which present queue the overlay draws on, queues handed out while the device is made, one present's semaphores
# (vk_present.h, inbox 80)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/vk_present_test.cpp" -o "$out/vk_present_test"
"$out/vk_present_test"
# imgui.ini read and written on its own thread, never on the present call (ini_file.h, inbox 50)
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=thread "$here/ini_file_test.cpp" -o "$out/ini_file_test"
"$out/ini_file_test"
# which renderer call is the main menu's Settings entry (another module wrapping the game's call): plain logic
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/menu_site_test.cpp" -o "$out/menu_site_test"
"$out/menu_site_test"
# which of Kiln's rows a game menu draws (mods' rows past a few would push Quit off the screen): plain logic
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../core/abi" "$here/menu_rows_test.cpp" -o "$out/menu_rows_test"
"$out/menu_rows_test"
# the scrolling pause menu's rules: begin/end pairing, when it scrolls, the crash guard (menu_scroll.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../core/abi" "$here/menu_scroll_test.cpp" -o "$out/menu_scroll_test"
"$out/menu_scroll_test"
bash "$here/run-menu-scroll-host.sh"
# its layouts from sigdb's captures on read-only client copies (read as files, never run): each value as 32.13 compiled
# in, each lost probe holds ui.menu_scroll alone (menu_scroll_sigdb_test.py; slow: one sigdb resolve per probe)
if [[ -n ${KILN_CLIENT_EXE:-} ]]; then
    python3 -I "$here/menu_scroll_sigdb_test.py" --exe "$KILN_CLIENT_EXE" ${KILN_CLIENT_NEW_EXE:+--exe "$KILN_CLIENT_NEW_EXE"}
else
    echo "SKIP menu_scroll signatures: supply KILN_CLIENT_EXE (a static client copy)"
fi
# the preview's stock factory/target layouts, the footer's text object and window call from sigdb's captures on read-only
# client copies: each value as 32.13 compiled in, each lost probe holds its own feature alone (ui_layouts_sigdb_test.py)
if [[ -n ${KILN_CLIENT_EXE:-} ]]; then
    python3 -I "$here/ui_layouts_sigdb_test.py" --exe "$KILN_CLIENT_EXE" ${KILN_CLIENT_NEW_EXE:+--exe "$KILN_CLIENT_NEW_EXE"}
else
    echo "SKIP ui layout signatures: supply KILN_CLIENT_EXE (a static client copy)"
fi
# the middle and side mouse buttons and the wheel as key presses: twins of raw records and messages, notches (mouse_press.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/mouse_press_test.cpp" -o "$out/mouse_press_test"
"$out/mouse_press_test"
# the kiln.log line at the first wheel turn the game gets in play: the foreground window and the process's top-level windows
# (process_windows.h; a mod with its own low-level mouse hook, such as Advanced Terrain Edit): plain logic
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/process_windows_test.cpp" -o "$out/process_windows_test"
"$out/process_windows_test"
# a game controller's buttons as key presses (0.2.0-dev.30.5): codes, pad modifiers, order, what the game keeps (pad_keys.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/pad_keys_test.cpp" -o "$out/pad_keys_test"
"$out/pad_keys_test"
# kiln.ui.input (0.2.0-dev.31.13): a press an owner takes is its own until the release; focus loss, a world change, unload,
# the stuck-press guard, the controllers' view; own_parity.json, which the test kit's fake replays too (input_own.h, pad_view.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -I"$here/../../../third_party" -I"$here/../../../core/abi" \
    "$here/input_own_test.cpp" -o "$out/input_own_test"
"$out/input_own_test" "$here/own_parity.json"
# the same tables under ThreadSanitizer: the window thread and the pads' polling threads share them
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=thread -I"$here/../../../third_party" -I"$here/../../../core/abi" \
    "$here/input_own_test.cpp" -o "$out/input_own_tsan_test"
"$out/input_own_tsan_test" "$here/own_parity.json" >/dev/null
# the game input paths kiln.ui.input relies on, on the client exe when it is installed (read only; docs/re/input-ownership.md)
PYTHONDONTWRITEBYTECODE=1 python3 "$here/input_own_re_test.py"
# Issue 44: scoped chat Up/Down and UI-thread queue must never steal gameplay or releases.
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined "$here/chat_keys_test.cpp" -o "$out/chat_keys_test"
"$out/chat_keys_test"
# the same under ThreadSanitizer: the window thread's key router against the render thread's completion state
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=thread "$here/chat_keys_test.cpp" -o "$out/chat_keys_tsan_test"
"$out/chat_keys_tsan_test"
# Issue 44 phase 5 (lane chat-pad): a controller's buttons in the chat field and the pad keyboard's sigdb names
KILN_OUT=$KILN_OUT bash "$here/chat_pad_test.sh"
# Issue 44 Phase 1b: bounded, UTF-8-valid editor snapshots and revision-safe replacement.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/chat_completion_text_test.cpp" -o "$out/chat_completion_text_test"
"$out/chat_completion_text_test"
# Completion is an internal append-only kiln.ui tail; keep ABI offsets verified in the standard native suite.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../core/abi" \
    "$here/chat_completion_abi_test.cpp" -o "$out/chat_completion_abi_test"
"$out/chat_completion_abi_test"
# Issue 44 Phase 1c: bounded reverse history search, matching, UTF-16/UTF-8 and distinct entries.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/chat_search_test.cpp" -o "$out/chat_search_test"
"$out/chat_search_test"
# The game's own chat in an offline world (lane chat-offline): the three mid hooks' decisions, the line queue, the ops
bash "$here/chat_offline_test.sh"
# Issue 44: history draft, commands-only persistence policy, sensitive text, UTF-8.
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/chat_history_test.cpp" -o "$out/chat_history_test"
"$out/chat_history_test"
# Issue 44 phase 2: rich chat lines (decoder, markup, cache, crash guard, the two hooks over a fake frame)
bash "$here/chat_rich_test.sh"
# Issue 44 phases 3 and 4: clickable lines' geometry and checks, the chat log's store (chat_click.h, chat_log.h)
bash "$here/chat_click_test.sh"
# Issue 44: chat-history.json's format, and its writer thread (the UI thread never waits for the disk; chat_store.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -I"$here/../../../third_party" "$here/chat_store_test.cpp" \
    -o "$out/chat_store_test"
"$out/chat_store_test"
# one key press counts once, also across a focus loss (key_hold.h, GitHub issue 39): plain logic
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/key_hold_test.cpp" -o "$out/key_hold_test"
"$out/key_hold_test"
# a key press a mod sends while a Kiln text field has the keyboard stays out of the field (text_keep.h, HadToRegister's
# "tb"): plain logic
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/text_keep_test.cpp" -o "$out/text_keep_test"
"$out/text_keep_test"
# the pad Kiln's screens follow: every poll per user, a stick back at centre included, dead zones (pad_slots.h, kiln#123)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/pad_slots_test.cpp" -o "$out/pad_slots_test"
"$out/pad_slots_test"
# the device used last, the controller glyph family, the left stick as the D-pad, the right stick as scroll keys and
# kiln.ui.widgets' input snapshot (input_device.h, 0.2.0-dev.32.2); who takes Back while the Kiln menu shows (back_key.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../core/abi" "$here/input_device_test.cpp" \
    -o "$out/input_device_test"
"$out/input_device_test"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/back_key_test.cpp" -o "$out/back_key_test"
"$out/back_key_test"
# Repeat-window configuration on the render thread alongside key events on the window thread.
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=thread "$here/key_hold_thread_test.cpp" -o "$out/key_hold_thread_test"
"$out/key_hold_thread_test"
# key names and which key a binding means on any layout (key_names.h, GitHub issue 33): plain logic
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/key_names_test.cpp" -o "$out/key_names_test"
"$out/key_names_test"
# the window procedure chain (another mod subclassing the game window after Kiln): fake window functions
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/chain_host" "$here/wndproc_chain_test.cpp" -o "$out/wndproc_chain_test"
"$out/wndproc_chain_test"
# (UBSan errors stop it: a misaligned read of the game's config, as the cancel sound's was until 0.2.0-dev.32.12, fails)
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -I"$here/stubs" -I"$here/../../../core/abi" "$here/menu_page_host_test.cpp" -o "$out/menu_page_host_test"
# the game's popup panels over its UI, for Ui.Inventory's marks (popups.cpp, GitHub issue 117): a fake builder, frame and
# node, the error popup byte; and the sigdb definitions' anchors on the client exe when it is installed (read only)
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined \
    -I"$here/stubs" -I"$here/../../../core/abi" "$here/popups_host_test.cpp" -o "$out/popups_host_test"
"$out/popups_host_test"
python3 -I "$here/popups_sigdb_test.py"
"$out/menu_page_host_test"
# Kiln's line in the main menu's footer: its text, its mark's place, when Kiln's copy runs (menu_footer.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/menu_footer_test.cpp" -o "$out/menu_footer_test"
"$out/menu_footer_test" "$here/../../../../sigdb/symbols/client.d/ui.json"
# which HUD screens have a target entity: keen::HudScreenType's names from the build's reflection (hud_screens.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/hud_screens_test.cpp" -o "$out/hud_screens_test"
"$out/hud_screens_test"
# Kiln's own texts kiln.ui draws (ui_text.h): the handoff from Kiln.Ui, English fallback, plurals, placeholders, and the
# built-in English against runtime/locales/en.json
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../third_party" "$here/ui_text_test.cpp" -o "$out/ui_text_test"
"$out/ui_text_test" "$here/../../../../runtime/locales/en.json"
# kiln.ui.theme's pure rules: design tokens, overrides, easing, the one UI scale, nine-slice maths, art and sound tables,
# sound cooldowns (theme_tokens.h, ui_scale.h, nine_slice.h, game_art.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../core/abi" "$here/theme_test.cpp" -o "$out/theme_test"
"$out/theme_test"
# the display's scale and a live Windows display-scale change: the rule, simulated WM_DPICHANGED / WM_DISPLAYCHANGE /
# monitor moves, the window thread's notes taken at the render thread's frame start (display_scale.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined "$here/display_scale_test.cpp" -o "$out/display_scale_test"
"$out/display_scale_test"
# kiln.ui.chrome's pure rules: the window frame's geometry, the scale switch, the notices' timing, stagger, places,
# stacking, sizes and word wrap, the HUD anchors (window_skin.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../core/abi" "$here/window_skin_test.cpp" -o "$out/window_skin_test"
"$out/window_skin_test"
# kiln.ui.widgets' scroll list rules: rows in view, "12-19 of 46", the rail and thumb, cut fades, the selection-follow
# rule, key steps, the right stick, positions kept per id (list_scroll.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../core/abi" "$here/list_scroll_test.cpp" -o "$out/list_scroll_test"
"$out/list_scroll_test"
# kiln.ui.widgets' pure rules: the ABI's layout, the states, hover and press timing, the slider's numbers and the owner's
# wheel rule, the search field's clear rules, choices, badge colours, the hint glyphs (widgets_state.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$here/../../../core/abi" "$here/widgets_test.cpp" -o "$out/widgets_test"
"$out/widgets_test"
# the offline render harness's check on its placeholders (no game data; render_harness/README.md): the theme service, the
# scale from a game canvas, every art name and sound resolved, the four faces, sounds through a fake kiln.audio
bash "$here/render_harness/run.sh" --check --no-game
# which of the game's fonts gives the overlay a Chinese, Japanese or Korean language's glyphs (font_group.h), made-up data
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined "$here/font_group_test.cpp" -o "$out/font_group_test"
"$out/font_group_test"
# the footer function's copy keeps its meaning (code_clone.h, Zydis from safetyhook); also over the game's own footer
# function when the client exe is installed (read only)
safetyhook=$here/../../../third_party/safetyhook
[[ $out/zydis.o -nt $safetyhook/Zydis.c ]] || gcc -O1 -g -w -I"$safetyhook" -c "$safetyhook/Zydis.c" -o "$out/zydis.o"
g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$safetyhook" "$here/code_clone_test.cpp" "$out/zydis.o" \
    -o "$out/code_clone_test"
"$out/code_clone_test"

imgui=$here/../../../third_party/imgui
# Dear ImGui once, as objects, for both ImGui tests
for f in imgui imgui_draw imgui_tables imgui_widgets; do
    [[ $out/$f.o -nt $imgui/$f.cpp ]] || g++ -std=c++20 -O1 -g -w -fsanitize=address,undefined -I"$imgui" -c "$imgui/$f.cpp" -o "$out/$f.o" &
done
wait
objs=("$out/imgui.o" "$out/imgui_draw.o" "$out/imgui_tables.o" "$out/imgui_widgets.o")
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined \
    -I"$here/stubs" -I"$here/../../../core/abi" -I"$imgui" -I"$imgui/vulkan-headers/include" \
    "$here/render_host_test.cpp" "${objs[@]}" -o "$out/render_host_test"
"$out/render_host_test"
g++ -std=c++20 -O1 -g -Wall -Wextra -pthread -fsanitize=address,undefined \
    -I"$here/stubs" -I"$here/../../../core/abi" -I"$imgui" \
    "$here/wheel_host_test.cpp" "${objs[@]}" -o "$out/wheel_host_test"
"$out/wheel_host_test"
# the pointer, held buttons and drag and drop between widgets (draw_slots_pointer.inl, 0.2.0-dev.30.3, GitHub issue 113)
g++ -std=c++20 -O1 -g -Wall -Wextra -Wno-unused-function -fsanitize=address,undefined \
    -I"$here/../../../core/abi" -I"$imgui" "$here/pointer_drag_test.cpp" "${objs[@]}" -o "$out/pointer_drag_test"
"$out/pointer_drag_test"
# kiln.ui.blocks' slots for the richer UI blocks: controlled tabs and trees, item state, text fields with Kiln's flags
# (draw_slots_blocks.inl, 0.2.0-dev.31, dossier 09)
g++ -std=c++20 -O1 -g -Wall -Wextra -Wno-unused-function -fsanitize=address,undefined \
    -I"$here/../../../core/abi" -I"$imgui" "$here/blocks_slots_test.cpp" "${objs[@]}" -o "$out/blocks_slots_test"
"$out/blocks_slots_test"
# the looks: the game's colours through reflection, the player's look, themes, mod fonts (style.cpp, look_palette.h, font_budget.h)
g++ -std=c++20 -O1 -g -Wall -Wextra -Wno-unused-function -pthread -fsanitize=address,undefined \
    -I"$here/stubs" -I"$here/.." -I"$here/../../../core/abi" -I"$imgui" -I"$here/../../../third_party" \
    "$here/style_host_test.cpp" "${objs[@]}" -o "$out/style_host_test"
"$out/style_host_test"
# the game's Chinese, Japanese and Korean fonts in the overlay's atlas (style.cpp, font_group.h): made-up resource, system TTF
# (KILN_TEST_CJK_FONT=<an extracted CJK TTF/OTF, outside the tree> also checks a real CJK glyph)
g++ -std=c++20 -O1 -g -Wall -Wextra -Wno-unused-function -pthread -fsanitize=address,undefined \
    -I"$here/stubs" -I"$here/.." -I"$here/../../../core/abi" -I"$imgui" -I"$here/../../../third_party" \
    "$here/group_host_test.cpp" "${objs[@]}" -o "$out/group_host_test"
"$out/group_host_test"
PYTHONDONTWRITEBYTECODE=1 python3 "$here/render_sigdb_test.py"
# chat history's sigdb names are all gated by chat.ui.input; with the client exe installed, its layout resolves (read only)
PYTHONDONTWRITEBYTECODE=1 python3 "$here/chat_sigdb_test.py"
# the offline chat's sites (chat.ui.offline): names gated and builds listed; with KILN_CHAT_OFFLINE_EXES (or
# KILN_CLIENT_EXE) every site is checked in the exes (read as files)
PYTHONDONTWRITEBYTECODE=1 python3 "$here/chat_offline_sigdb_test.py"
PYTHONDONTWRITEBYTECODE=1 python3 "$here/per_caller_test.py"
# Confirmation qualification reads static PE copies only; never launch these paths.
echo "== ui_confirm_sigdb_test.py"
if [[ -n ${KILN_CLIENT_EXE:-} && -n ${KILN_SERVER_EXE:-} ]]; then
    python3 -I "$here/ui_confirm_sigdb_test.py" --client "$KILN_CLIENT_EXE" --server "$KILN_SERVER_EXE"
else
    echo "SKIP confirmation signatures: supply KILN_CLIENT_EXE and KILN_SERVER_EXE static copies"
fi
# Optional exact-build qualification only: these .exe paths are read as PE data, NEVER launched (kiln#167 step 2a).
if [[ -n ${KILN_CLIENT_EXE:-} ]]; then
    : "${KILN_SERVER_EXE:?character preview qualification also needs a read-only server executable copy}"
    python3 -I "$here/character_preview_sigdb_test.py" --client "$KILN_CLIENT_EXE" --server "$KILN_SERVER_EXE"
fi
# The game's screens about an entity (ui.entity_screens): static PE copies only, read, never launched.
echo "== ui_entity_screens_sigdb_test.py"
if [[ -n ${KILN_CLIENT_EXE:-} && -n ${KILN_SERVER_EXE:-} ]]; then
    PYTHONDONTWRITEBYTECODE=1 python3 -I "$here/ui_entity_screens_sigdb_test.py" --client "$KILN_CLIENT_EXE" --server "$KILN_SERVER_EXE"
else
    echo "SKIP entity screen signatures: supply KILN_CLIENT_EXE and KILN_SERVER_EXE static copies"
fi
# 0.2.0-dev.32.3: what proves a chest, factory or altar screen opened (client), and the server's check before it
# (ui.entity_check, both exes); 0.2.0-dev.32.11 (kiln#179): NPC crafting through the game's NPC window. Static PE copies
# only, read, never launched. 0.2.0-dev.32.16 (kiln#181): an entity screen's navigation bar (ui.entity_screens.nav).
for t in ui_entity_screens_v2_sigdb_test.py ui_entity_check_sigdb_test.py ui_entity_screens_npc_sigdb_test.py \
    ui_entity_screens_nav_sigdb_test.py; do
    echo "== $t"
    if [[ -n ${KILN_CLIENT_EXE:-} && -n ${KILN_SERVER_EXE:-} ]]; then
        PYTHONDONTWRITEBYTECODE=1 python3 -I "$here/$t" --client "$KILN_CLIENT_EXE" --server "$KILN_SERVER_EXE"
    else
        echo "SKIP $t: supply KILN_CLIENT_EXE and KILN_SERVER_EXE static copies"
    fi
done
# 0.2.0-dev.32.15 (EMBER #14b): mods' rows on the game's own screens (ui.screen_rows.*): the naming contract always,
# every screen's sites and value recipe with a client copy (read as a file, never launched).
echo "== ui_screen_rows_sigdb_test.py"
if [[ -n ${KILN_CLIENT_EXE:-} ]]; then
    PYTHONDONTWRITEBYTECODE=1 python3 -I "$here/ui_screen_rows_sigdb_test.py" --client "$KILN_CLIENT_EXE"
else
    PYTHONDONTWRITEBYTECODE=1 python3 -I "$here/ui_screen_rows_sigdb_test.py"
fi
