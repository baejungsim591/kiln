# kiln.ui: the client overlay (Dear ImGui 1.93.0 + its Win32 and Vulkan backends, vendored in third_party/imgui).
set(KILN_IMGUI "${CMAKE_SOURCE_DIR}/third_party/imgui")
add_library(kiln-imgui STATIC
    ${KILN_IMGUI}/imgui.cpp ${KILN_IMGUI}/imgui_draw.cpp ${KILN_IMGUI}/imgui_tables.cpp ${KILN_IMGUI}/imgui_widgets.cpp
    ${KILN_IMGUI}/backends/imgui_impl_win32.cpp ${KILN_IMGUI}/backends/imgui_impl_vulkan.cpp imgui_hooks.cpp)
# Kiln's ImGui configuration (kiln_imconfig.h, 0.2.0-dev.32.17): a failed check inside ImGui goes to kiln.ui's hooks
# (imgui_hooks.cpp, imgui_errors.h), never to a box or an abort. PUBLIC: every file that includes imgui.h with this
# library sees the same IM_ASSERT. The Vulkan backend has private partial-resource cleanup guards for a throwing result callback.
target_include_directories(kiln-imgui PUBLIC ${KILN_IMGUI} ${KILN_IMGUI}/vulkan-headers/include ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(kiln-imgui PUBLIC IMGUI_IMPL_VULKAN_NO_PROTOTYPES VK_NO_PROTOTYPES IMGUI_IMPL_WIN32_DISABLE_GAMEPAD
    IMGUI_USER_CONFIG="kiln_imconfig.h")
target_compile_options(kiln-imgui PRIVATE -w)

# The upscaler swap (phase B, upscale.cpp) and its backends: AMD FSR (upscale_amd.cpp) and Intel XeSS (upscale_xess.cpp;
# upscale_xess_none.cpp stands in while it is not in the tree).
set(KILN_UI_UPSCALE upscale.cpp upscale_mv.cpp upscale_probe.cpp upscale_amd.cpp)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/upscale_xess.cpp")
    list(APPEND KILN_UI_UPSCALE upscale_xess.cpp)
else()
    list(APPEND KILN_UI_UPSCALE upscale_xess_none.cpp)
endif()
kiln_service(ui ui.cpp overlay_guard.cpp fog_patch.cpp fog_shader.cpp vk.cpp graphics.cpp input.cpp input_own.cpp keys.cpp game.cpp menu_page.cpp popups.cpp menu_scroll.cpp menu_footer.cpp style.cpp theme.cpp game_art.cpp ui_scale.cpp window_skin.cpp widgets_core.cpp widgets_list.cpp render.cpp render_texture.cpp faces.cpp faces_depth.cpp gpu_frames.cpp native_images.cpp native_images_core.cpp character_preview.cpp outline.cpp gate_kind.cpp wheel.cpp chat_input_probe.cpp chat_offline.cpp chat_rich.cpp chat_click.cpp chat_log.cpp chat_colors.cpp owner_retire.cpp ${KILN_UI_UPSCALE})
target_link_libraries(kiln-ui PRIVATE kiln-imgui user32 imm32 dwmapi gdi32)
target_include_directories(kiln-ui PRIVATE ${CMAKE_SOURCE_DIR}/third_party/ffx)  # AMD's FSR API headers (MIT)


# Opt-in build target, never packaged: real third-party addon against Kiln's production input and startup gate.
add_executable(ui-addon-harness EXCLUDE_FROM_ALL tests/addon_harness/harness.cpp input.cpp input_own.cpp keys.cpp
    ${CMAKE_SOURCE_DIR}/core/src/foreign_scan.cpp)
target_include_directories(ui-addon-harness PRIVATE . ${CMAKE_SOURCE_DIR}/core/src ${CMAKE_SOURCE_DIR}/core/abi
    ${KILN_GENERATED_DIR} ${CMAKE_SOURCE_DIR}/third_party)
target_link_libraries(ui-addon-harness PRIVATE kiln-safetyhook kiln-imgui user32 imm32 dwmapi gdi32)
# Opt-in build target, never packaged: the window procedure's input records for native subscribers (kiln_ui.h v5) on a
# message-only window under Wine (tests/test-window-input-wine.sh).
add_executable(ui-window-input-test EXCLUDE_FROM_ALL tests/window_input/harness.cpp input.cpp input_own.cpp keys.cpp
    owner_retire.cpp)
target_include_directories(ui-window-input-test PRIVATE . ${CMAKE_SOURCE_DIR}/core/abi ${CMAKE_SOURCE_DIR}/third_party)
target_link_libraries(ui-window-input-test PRIVATE kiln-safetyhook kiln-imgui user32 imm32 dwmapi gdi32)
# Its stand-in xinput1_4.dll next to it (XInputGetStateEx at ordinal 100, as Windows' and Wine's): the XInput hooks.
add_library(ui-xinput-fake SHARED EXCLUDE_FROM_ALL tests/window_input/xinput_fake.cpp tests/window_input/xinput_fake.def)
set_target_properties(ui-xinput-fake PROPERTIES PREFIX "" OUTPUT_NAME xinput1_4)
add_dependencies(ui-window-input-test ui-xinput-fake)
# Production outline_info against the released 24-byte, 4-aligned caller record, without a game or renderer.
add_executable(ui-outline-abi-test EXCLUDE_FROM_ALL tests/outline_abi_test.cpp)
target_include_directories(ui-outline-abi-test PRIVATE . ${CMAKE_SOURCE_DIR}/core/abi ${CMAKE_SOURCE_DIR}/third_party)
target_link_libraries(ui-outline-abi-test PRIVATE kiln-safetyhook)
# Opt-in build targets, never packaged: the LoadLibraryExW hook (load_hook.h) in a Windows process under Wine, with the
# three libraries it loads (tests/test-load-hook-wine.sh).
add_executable(ui-load-hook-test EXCLUDE_FROM_ALL tests/load_hook/harness.cpp)
target_include_directories(ui-load-hook-test PRIVATE .)
target_link_libraries(ui-load-hook-test PRIVATE kiln-safetyhook)
add_library(ui-load-hook-plain SHARED EXCLUDE_FROM_ALL tests/load_hook/fixture.cpp)
add_library(ui-load-hook-blocker SHARED EXCLUDE_FROM_ALL tests/load_hook/fixture.cpp)
target_compile_definitions(ui-load-hook-blocker PRIVATE FIXTURE_BLOCKER)
add_library(ui-load-hook-nested SHARED EXCLUDE_FROM_ALL tests/load_hook/fixture.cpp)
target_compile_definitions(ui-load-hook-nested PRIVATE FIXTURE_NESTED)
add_library(ui-addon-inert SHARED EXCLUDE_FROM_ALL tests/addon_harness/fixture.cpp)
add_library(ui-addon-forwarded SHARED EXCLUDE_FROM_ALL tests/addon_harness/fixture.cpp)
target_compile_definitions(ui-addon-forwarded PRIVATE FORWARDED_SHUTDOWN)
# Opt-in build target, never packaged: code_copy_win.h (the main menu's footer copy) on a function of its own exe under
# plain Wine (tests/test-code-copy-wine.sh).
add_executable(ui-code-copy-test EXCLUDE_FROM_ALL tests/code_copy_wine/harness.cpp)
target_include_directories(ui-code-copy-test PRIVATE .)
target_link_libraries(ui-code-copy-test PRIVATE kiln-safetyhook)
