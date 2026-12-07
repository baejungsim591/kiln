/* SPDX-License-Identifier: MIT
 * kiln.render v9 (client only): per-frame drawing for mods on top of the game's picture, in screen space and at world
 * positions; v2 (0.2.0-dev.30.3, appended) outlines an entity's model with the game's own highlight. Registered by kiln-ui.dll next to kiln.ui (native/core/abi/services/kiln_ui.h), whose overlay frame it
 * draws into. Usage: docs/kiln/render.md. RE: docs/re/client-render.md ("The camera").
 *
 * Frames
 *  - Drawing happens inside a kiln.ui frame callback (kiln_ui.h subscribe_frame): the game's render thread, once per
 *    presented frame while the overlay draws. acquire_frames asks for a frame at every present (as a HUD line would);
 *    release gives it back (it does not unsubscribe the callback). Before unloading, unsubscribe from outside a callback,
 *    then release the frame handle, before revoking the owner. Unsubscribe waits for an in-flight frame callback;
 *    owner_revoke cancels its callbacks and releases frame demand without waiting. acquire_frames and outline return
 *    KILN_ERR_REVOKED for a retired owner. With nothing acquired and nothing else on the overlay the presents pass through
 *    untouched.
 *  - A frame that draws nothing records no GPU work (kiln.ui skips the submit when ImGui's draw data is empty), so a
 *    per-frame callback that only computes costs CPU time only.
 *  - Everything below is drawn on ImGui's background list: under every Kiln window, screen, HUD line and toast, over
 *    the game's picture (including the game's own HUD).
 * Camera
 *  - The view the game renders with, as the client wrote it this frame (the local player's camera: position, rotation,
 *    vertical field of view, aspect, near and far planes). Read on the game's main thread by a hook where the client
 *    fills it (feature render.camera); camera() returns the latest copy on any thread. Camera shake is not included.
 *  - Spaces: world metres, x east, y up, z north (left-handed); camera space x right, y up, z forward (+z = into the
 *    screen). Pixels: origin top left, y down.
 * Threads: draw functions only inside a frame callback (elsewhere they do nothing); camera, world_to_screen, status,
 * acquire_frames, release: any thread.
 * Outlines (v2, appended after image; check header.size >= offsetof(KilnRenderApi, outline_status) + sizeof(void*))
 *  - The game draws every render instance with a highlight group (keen::HighlightColorIndex, a byte on the instance) and
 *    colours each group from its palette (keen::HighlightColorPaletteSettings in the RenderSystemResource). The game uses
 *    InvalidState 1, ValidState 2 and MutedState 3 for the building cursor's hovered entity (and the ConstructionCursor
 *    preview); Group1 to Group3 (4 to 6) are transparent in its palette and unused; Group4 (7) is orange and unused by the
 *    game itself. RE: docs/re/client-render.md "Highlight groups (outlines)".
 *  - Kiln keeps two groups for mods, Group1 (4) and Group2 (5), and colours them itself (their palette entries are
 *    replaced as the renderer reads them; a pulse breathes the colour). Each distinct (colour, pulse) pair in use takes
 *    one of the two; a third pair at once shares the group whose colour is nearest (reported as merged). Group3 and
 *    Group4 stay free for other tools (Greeneye's Quick Deposit uses 6, Find and The Worst Map Mod use 7).
 *  - outline(owner, entity, opts, out): asks for an outline of the client-world entity (a replicated entity has the
 *    server's id) until outline_remove, outline_clear, duration_ms, the entity's despawn or the end of the client world.
 *    Requests on one entity: the highest priority wins, then the newest; the others wait (state WAITING, reason
 *    OUTSHONE) and take over when it goes. When more than two (colour, pulse) pairs are in use, the pairs of the highest
 *    priority winners (then the newest) keep the two groups. The game's own highlight wins over every mod unless the
 *    player's kiln.json "ui": {"outlines": "mods-first"} says otherwise; "off" turns mod outlines off (requests are
 *    accepted and wait). Mods-first covers only the game's groups 1 to 3: another tool's group (6, 7) is never taken.
 *  - Mechanism: the first request installs, on the game's main thread at a safe point, a checked mid hook on each of the
 *    renderer's two palette reads of Group1 and Group2 (feature ui.world_outline) and an After stage on the client
 *    world's dynamic_render_model program (kiln.world game_program_wrap). That stage, once per client step on the world's
 *    thread, sets and restores the group of each outlined entity's model instance through the renderer's own setter, the
 *    way the game's render programs do. It only takes an instance whose group is 0 or Kiln's, and gives it back to 0 when
 *    the outline ends (unless someone else changed it since). With no request left the stage is removed again; the
 *    palette hooks then pass the game's colours through. Nothing is installed for a player whose mods never ask.
 *  - Entities drawn through ModelComponent (props, chests, stations, NPCs, creatures, dropped items) can be outlined;
 *    voxel models and the terrain cannot (state WAITING, reason NO_MODEL). The game's highlight is drawn with the model
 *    and hidden by what stands in front of it: there is no through-walls mode.
 *  - Threads: every outline function on any thread. */
#ifndef KILN_RENDER_H
#define KILN_RENDER_H
#include "../kiln_api.h"
#ifdef __cplusplus
extern "C" {
#endif

#define KILN_RENDER_SERVICE "kiln.render"
#define KILN_RENDER_VERSION 9u /* v2: outlines (0.2.0-dev.30.3); v3: THROUGH_WALLS and outline_info's position
                                  (0.2.0-dev.30.5, no new member); v4: text_styled (0.2.0-dev.32.2); v5: outline_shape
                                  and outline_shape_status, the model shape of a through-walls request (0.2.0-dev.32.13);
                                  v6: image_quad and render textures with frame capture (0.2.0-dev.32.14); v7: world
                                  faces tested against the scene depth (0.2.0-dev.32.16); v8: gpu_frames, the game's GPU
                                  frame clock (0.2.0-dev.32.17); v9: KILN_RENDER_OUTLINE_NO_SHAPES (0.2.0-dev.32.28, no new
                                  member) */

/* text flags */
enum {
    KILN_RENDER_TEXT_SHADOW = 1u,      /* a dark copy one pixel down-right */
    KILN_RENDER_TEXT_OUTLINE = 2u,     /* a dark outline (four copies) */
    KILN_RENDER_TEXT_CENTER_X = 4u,    /* x is the text's centre */
    KILN_RENDER_TEXT_CENTER_Y = 8u,    /* y is the text's middle */
    KILN_RENDER_TEXT_RIGHT = 16u,      /* x is the text's right edge */
};

/* Game text styles (v4, since 0.2.0-dev.32.2). Kiln-owned ids, not game reflection names. */
enum {
    KILN_TEXT_STYLE_NONE = 0,
    KILN_TEXT_STYLE_PLAYER_NAME = 1,
    KILN_TEXT_STYLE_MAP_PLAYER_NAME = 2,
    KILN_TEXT_STYLE_MAP_LABEL = 3,
    KILN_TEXT_STYLE_PLACE_NAME = 4,
    KILN_TEXT_STYLE_BOSS_NAME = 5,
    KILN_TEXT_STYLE_TITLE = 6,
    KILN_TEXT_STYLE_NOTICE = 7,
    KILN_TEXT_STYLE_HINT = 8,
    /* Kiln's game-look type scale (kiln.ui.theme, experimental): the design's styles in the game's faces, sized in UI
     * units at the UI scale (kiln_ui_theme.h KilnUiScale) and the player's text scale; a mod's push_tokens changes them
     * for its own drawing. Older kiln.render draws them as NONE. */
    KILN_TEXT_STYLE_UI_FIRST = 32,
    KILN_TEXT_STYLE_UI_SCREEN_TITLE = 32,  /* 46, bold capitals, tracked 0.035 em */
    KILN_TEXT_STYLE_UI_WINDOW_TITLE = 33,  /* 43, bold: window and detail titles */
    KILN_TEXT_STYLE_UI_SUBSECTION = 34,    /* 30, bold */
    KILN_TEXT_STYLE_UI_LIST_NAME = 35,     /* 25, bold: a row's name */
    KILN_TEXT_STYLE_UI_BODY = 36,          /* 24, regular */
    KILN_TEXT_STYLE_UI_CONTROL = 37,       /* 21, regular: values, choices, hints */
    KILN_TEXT_STYLE_UI_SECONDARY = 38,     /* 18, regular, secondary colour */
    KILN_TEXT_STYLE_UI_CAPTION = 39,       /* 16, bold capitals, tracked 0.095 em */
    KILN_TEXT_STYLE_UI_MARK = 40,          /* 14, bold capitals, tracked 0.095 em, gold */
    KILN_TEXT_STYLE_UI_TAB = 41,           /* 18, bold capitals, tracked 0.045 em */
    KILN_TEXT_STYLE_UI_BUTTON = 42,        /* 21, bold, the buttons' cream */
    KILN_TEXT_STYLE_UI_KEYCAP = 43,        /* 15, bold, dark: a key cap's legend */
    KILN_TEXT_STYLE_UI_PLACEHOLDER = 44,   /* 22, italic: an empty field's hint */
    KILN_TEXT_STYLE_UI_LAST = 44,
};

typedef struct KilnRenderCamera {
    uint32_t size;          /* set to sizeof(KilnRenderCamera) before calling camera() */
    uint8_t valid;          /* a camera was written in the last 500 ms (may remain valid briefly after leaving play) */
    uint8_t available;      /* the camera hook runs on this build (feature render.camera) */
    uint8_t reserved[2];
    double position[3];     /* metres */
    float rotation[4];      /* quaternion x y z w: camera space -> world (rotate (0,0,1) for the view direction) */
    float fov_y;            /* vertical field of view, radians */
    float aspect;           /* width / height the game projects with */
    float near_plane, far_plane; /* metres */
    float distance;         /* the third-person camera's distance from its pivot (the character), metres */
    float reserved2;
    uint64_t frame;         /* camera writes since start (one per client frame) */
    uint32_t age_ms;        /* since the last write */
    uint32_t reserved3;
} KilnRenderCamera;

typedef struct KilnRenderStatus {
    uint32_t size;          /* set to sizeof(KilnRenderStatus) before calling */
    uint8_t camera;         /* feature render.camera hooked */
    uint8_t camera_valid;   /* see KilnRenderCamera.valid */
    uint8_t reserved[2];
    uint32_t frame_holders; /* acquire_frames handles held */
    uint64_t camera_frames; /* camera writes seen */
    uint64_t draws;         /* draw calls since start */
} KilnRenderStatus;

/* ---- outlines (v2) ---- */
/* KilnRenderOutline.flags */
enum {
    KILN_RENDER_OUTLINE_PULSE = 1u, /* the colour breathes (1.2 s period, 40 % to 100 % brightness) */
    /* 0.2.0-dev.30.5: also seen through walls. The game's highlight is depth-tested with the model (no flag of the game
     * draws it through walls: docs/re/client-render.md "Through walls"), so kiln.render only reads the entity's position
     * for this request at each client step (its RenderTransform's first WorldTransform, as kiln.markers' client anchors
     * do; outline_info's position) and Kiln.Ui draws a screen-space silhouette on its own UI layer. A kiln-core before
     * 0.2.0-dev.30.5 refuses the flag (KILN_ERR_INVALID_ARGUMENT). */
    KILN_RENDER_OUTLINE_THROUGH_WALLS = 2u,
    /* 0.2.0-dev.32.28 (v9, no new member): with THROUGH_WALLS, kiln.render reads no model shape for this request: the caller
     * draws the box (Kiln.Ui's SilhouetteShape.Box) and has no use for the mesh, and the stage's reads of the entity's model
     * instance are skipped (outline_shape answers KILN_RENDER_SHAPE_NONE for the request). The entity's position is still read
     * for outline_info. The model is still read for the entity while another live request on it has THROUGH_WALLS without
     * this bit. Without THROUGH_WALLS the bit does nothing. A kiln-core before v9 refuses the flag
     * (KILN_ERR_INVALID_ARGUMENT, like any unknown flag): send it only when header.version >= 9. */
    KILN_RENDER_OUTLINE_NO_SHAPES = 4u,
};
/* KilnRenderOutlineInfo.state */
enum {
    KILN_RENDER_OUTLINE_WAITING = 0, /* accepted, not shown now (reason says why) */
    KILN_RENDER_OUTLINE_SHOWN = 1,   /* the entity's model shows this request's colour */
    KILN_RENDER_OUTLINE_GAME = 2,    /* the game's own highlight (or another tool's group) shows instead, for now */
    KILN_RENDER_OUTLINE_ENDED = 3,   /* over for good (reason says why); the handle stays valid for outline_info */
};
/* KilnRenderOutlineInfo.reason */
enum {
    KILN_RENDER_OUTLINE_OK = 0,
    KILN_RENDER_OUTLINE_PENDING = 1,     /* WAITING: not applied yet (the next client step), or no client world */
    KILN_RENDER_OUTLINE_OUTSHONE = 2,    /* WAITING: another request on the entity wins (priority, then newest) */
    KILN_RENDER_OUTLINE_NO_MODEL = 3,    /* WAITING: the entity has no model instance now (hidden, not streamed, voxel) */
    KILN_RENDER_OUTLINE_SWITCHED_OFF = 4, /* WAITING: the player's kiln.json "ui": {"outlines": "off"} */
    KILN_RENDER_OUTLINE_REMOVED = 16,    /* ENDED: outline_remove or outline_clear */
    KILN_RENDER_OUTLINE_DESPAWNED = 17,  /* ENDED: the entity is gone from the client world */
    KILN_RENDER_OUTLINE_WORLD = 18,      /* ENDED: the client world ended (left the game, joined another) */
    KILN_RENDER_OUTLINE_EXPIRED = 19,    /* ENDED: duration_ms ran out */
    KILN_RENDER_OUTLINE_OWNER = 20,      /* ENDED: the owner was revoked (its mod unloaded) */
    KILN_RENDER_OUTLINE_FAILED = 21,     /* ENDED: the mechanism stopped (a hook or the stage failed); status says why */
};

typedef struct KilnRenderOutline {
    uint32_t size;        /* set to sizeof(KilnRenderOutline) */
    uint32_t rgba;        /* 0xRRGGBBAA; alpha 0 is refused */
    int32_t priority;     /* among mods' requests on the same entity: higher wins; ties: the newest. Also which colours
                             keep the two groups when more than two are in use */
    uint32_t flags;       /* KILN_RENDER_OUTLINE_* */
    uint32_t duration_ms; /* 0 = until removed */
    uint32_t reserved;    /* 0 */
} KilnRenderOutline;

typedef struct KilnRenderOutlineInfo {
    uint32_t size;      /* set to sizeof(KilnRenderOutlineInfo) before calling */
    uint32_t state;     /* KILN_RENDER_OUTLINE_WAITING / _SHOWN / _GAME / _ENDED */
    uint32_t reason;    /* KILN_RENDER_OUTLINE_* reason */
    KilnEntity entity;
    uint32_t group;     /* the game's highlight group this request's colour uses now (4 or 5), 0 when none */
    uint32_t merged;    /* 1: more than two colours are in use, this one shows with another's group */
    /* 0.2.0-dev.30.5 (record 56 bytes; a 24-byte record is still answered, without these): for a THROUGH_WALLS request, the
     * entity's position in metres at the latest client step (position_ok 1), else position_ok 0 (no such request, the
     * entity not here or its transform not readable now) and the position zero. position_step: the client step it is of. */
    uint32_t position_ok;
    uint32_t position_step;
    double position[3];
} KilnRenderOutlineInfo;

typedef struct KilnRenderOutlineStatus {
    uint32_t size;      /* set to sizeof(KilnRenderOutlineStatus) before calling */
    uint8_t available;  /* feature ui.world_outline resolved and the mechanism has not failed (kiln.world's wrap of
                           the client world's programs is asked for at the first request) */
    uint8_t installed;  /* the palette hooks are in */
    uint8_t staged;     /* the After stage on dynamic_render_model is active */
    uint8_t setting;    /* the player's kiln.json ui.outlines: 0 game-first (default), 1 mods-first, 2 off */
    uint32_t requests;  /* live requests (not ended) */
    uint32_t entities;  /* distinct entities with a live request */
    uint32_t shown;     /* entities whose model shows a Kiln group now */
    uint32_t game;      /* entities where the game's (or another tool's) highlight shows instead */
    uint32_t no_model;  /* entities without a model instance now */
    uint64_t sets;      /* renderer setter calls Kiln made (applies and restores) */
    uint64_t steps;     /* client steps the stage worked in */
    char detail[160];   /* why outlines are off or failed, in words, NUL-terminated; "" when all works */
} KilnRenderOutlineStatus;

/* ---- mesh shapes of through-walls requests (v5, since 0.2.0-dev.32.13) ----
 * For a THROUGH_WALLS request without NO_SHAPES (v9) whose outline shows (state SHOWN), kiln.render reads, once per client step inside the
 * render program that applies the outlines, the entity's model instance as the renderer holds it: its pose and its model
 * (the in-memory keen::RenderModel resource). The caller (Kiln.Ui) decodes the model's positions from its renderData
 * content blob and draws a silhouette in the model's shape. The instance's model and pose are reached as GreeneyeDS'
 * Quick Deposit and Find (MIT) reach them (sigdb client.d/outline.json, feature ui.world_outline.mesh); every layout of
 * the model, the mesh and the pose comes from kiln.types by name on the running build. */
/* KilnRenderOutlineShape.state */
enum {
    KILN_RENDER_SHAPE_OK = 0,         /* pose and head are of the entity's model instance at 'step' */
    KILN_RENDER_SHAPE_NONE = 1,       /* nothing now: not a THROUGH_WALLS request, one with NO_SHAPES, ended, not shown, or not read yet */
    KILN_RENDER_SHAPE_OFF = 2,        /* mesh shapes are off on this build (outline_shape_status' detail says why) */
    KILN_RENDER_SHAPE_UNREADABLE = 3, /* the instance's model or pose could not be read (out of range, faulted) */
};
typedef struct KilnRenderOutlineShape {
    uint32_t size;        /* set to sizeof(KilnRenderOutlineShape) before calling */
    uint32_t state;       /* KILN_RENDER_SHAPE_* */
    uint32_t step;        /* the client step the pose is of */
    uint32_t head_bytes;  /* the model head's length (below) */
    uint64_t model_key;   /* changes whenever the instance's model changes (FNV-1a 64 over the head) */
    double position[3];   /* the instance's position, metres */
    float rotation[4];    /* quaternion x y z w: model space -> world */
    float scale[3];
    uint32_t reserved;
} KilnRenderOutlineShape;
/* The model head: the keen::RenderModel resource as the game holds it in memory, from its first byte through the end of
 * its root struct and of its meshes and lods arrays (self-relative offsets intact; read it with kiln.types). */
typedef struct KilnRenderShapeStatus {
    uint32_t size;        /* set to sizeof(KilnRenderShapeStatus) before calling */
    uint8_t available;    /* feature ui.world_outline.mesh resolved, kiln.types has the layouts, nothing faulted */
    uint8_t reserved[3];
    uint32_t shapes;      /* entities whose shape was read at the latest client step */
    uint32_t reserved2;
    uint64_t reads;       /* model heads copied since start (a head is copied again only when its model changes) */
    char detail[160];     /* why mesh shapes are off, in words, NUL-terminated; "" when they work */
} KilnRenderShapeStatus;
/* ---- render textures (v6, since 0.2.0-dev.32.14) ----
 * A render texture is a GPU picture Kiln owns on the overlay's Vulkan device, of a size fixed at texture_create
 * (1..4096 a side), drawn with every kiln.ui image call through texture_image's handle (and image_quad). Its pixels come
 * from frame captures: texture_capture asks for a part of the picture the game presents (the game's 3D view and its HUD
 * and menus, with Kiln's screen effects and blurred backdrop when they show, never Kiln's overlay: windows, HUD lines,
 * render-event drawings), scaled into the texture at Kiln's next overlay frame. No game memory, hook or function is used:
 * the copy is a Vulkan blit in the overlay's own command buffer, before it draws (kiln.ui asks the game's swapchains for
 * TRANSFER_SRC usage where the surface offers it, as kiln.screen does). A texture keeps the swapchain's pixel
 * format and encoding (8-bit sRGB, HDR10 or scRGB), so it draws back as it was captured; read-back pixels are converted to
 * 8-bit sRGB RGBA.
 * Lifetime: owner-scoped. texture_release ends one, texture_clear an owner's, the owner's retirement (its mod unloads)
 * all of its; every texture also ends when the client world it was made in stops or another starts. An ended texture's
 * GPU image is destroyed once no overlay frame in flight uses it. Ended handles answer texture_info (state ENDED) until
 * the owner's next texture_clear.
 * Budget: 16 live textures and 128 MiB per owner, 64 textures and 512 MiB in all; per overlay frame at most 4 captures
 * and 8,294,400 destination pixels (one 3840x2160 picture; the oldest waiting capture always goes), and at most
 * 62,208,000 destination pixels a second in all; a repeating capture at most every 16 ms. What does not fit waits, in the
 * order asked (no younger capture takes the second's room an older one waits for).
 * Threads: every texture function on any thread. */
/* KilnRenderTextureInfo.state */
enum {
    KILN_RENDER_TEXTURE_WAITING = 0,     /* no picture yet (or the last one is stale: reason says why) */
    KILN_RENDER_TEXTURE_READY = 1,       /* a captured picture is in it and draws */
    KILN_RENDER_TEXTURE_ENDED = 2,       /* terminal: released, its owner retired, the world changed */
    KILN_RENDER_TEXTURE_FAILED = 3,      /* terminal: refused at creation (a limit) or its GPU image failed */
    KILN_RENDER_TEXTURE_UNAVAILABLE = 4, /* no render textures here (a server, the overlay off): detail says why */
};
/* KilnRenderTextureInfo.reason and texture_capture's refusals (KilnRenderTextureInfo.refusal) */
enum {
    KILN_RENDER_TEXTURE_OK = 0,
    KILN_RENDER_TEXTURE_NO_BACKEND = 1,      /* a dedicated server or a process without Kiln's overlay */
    KILN_RENDER_TEXTURE_OVERLAY_OFF = 2,     /* Kiln's overlay does not draw with Vulkan in this session */
    KILN_RENDER_TEXTURE_UNREADABLE = 3,      /* the game's swapchain cannot be copied from (the surface offers no TRANSFER_SRC) */
    KILN_RENDER_TEXTURE_FORMAT = 4,          /* the swapchain's pixel format cannot be blitted on this GPU */
    KILN_RENDER_TEXTURE_RELEASED = 5,        /* ENDED: texture_release or texture_clear */
    KILN_RENDER_TEXTURE_OWNER = 6,           /* ENDED: the owner retired (its mod unloaded) */
    KILN_RENDER_TEXTURE_WORLD = 7,           /* ENDED: the client world it was made in stopped, or another started */
    KILN_RENDER_TEXTURE_DEVICE = 8,          /* ENDED: the game's Vulkan device went away or changed */
    KILN_RENDER_TEXTURE_GPU_MEMORY = 9,      /* FAILED: the GPU image or its memory could not be made */
    KILN_RENDER_TEXTURE_OWNER_LIMIT = 10,    /* FAILED: the owner holds 16 live textures already */
    KILN_RENDER_TEXTURE_TOTAL_LIMIT = 11,    /* FAILED: 64 live textures exist */
    KILN_RENDER_TEXTURE_MEMORY_LIMIT = 12,   /* FAILED: over 128 MiB for the owner or 512 MiB in all */
    KILN_RENDER_TEXTURE_PICTURE_CHANGED = 13,/* WAITING: the swapchain's format or colour space changed since the capture */
    KILN_RENDER_TEXTURE_IMAGE_LIMIT = 14,    /* FAILED: kiln.ui's 960 overlay images exist */
};
/* KilnRenderCapture.flags */
enum {
    KILN_RENDER_CAPTURE_REPEAT = 1u,   /* capture again every interval_ms until STOP, release or the end */
    KILN_RENDER_CAPTURE_READBACK = 2u, /* also copy the pixels back for texture_read (8-bit sRGB RGBA) */
    KILN_RENDER_CAPTURE_STOP = 4u,     /* cancel the waiting or repeating capture (nothing else in the request is read) */
};
/* KilnRenderTextureInfo.flags */
enum {
    KILN_RENDER_TEXTURE_PENDING = 1u,   /* a capture waits for an overlay frame */
    KILN_RENDER_TEXTURE_REPEATING = 2u, /* a repeating capture is on */
    KILN_RENDER_TEXTURE_COVERED = 4u,   /* Kiln's screen pass (effects, backdrop) drew over the last captured frame */
    KILN_RENDER_TEXTURE_PIXELS = 8u,    /* read-back pixels of the last capture are ready (texture_read) */
};

typedef struct KilnRenderCapture {
    uint32_t size;        /* set to sizeof(KilnRenderCapture) */
    uint32_t flags;       /* KILN_RENDER_CAPTURE_* */
    float x0, y0, x1, y1; /* the source rectangle in 0..1 of the presented picture (top left 0,0); all 0 = the whole
                             picture. Stretched over the whole texture */
    uint32_t interval_ms; /* REPEAT: at least this long between captures (16..3600000) */
    uint32_t reserved;    /* 0 */
} KilnRenderCapture;      /* 32 bytes */

typedef struct KilnRenderTextureInfo {
    uint32_t size;        /* set to sizeof(KilnRenderTextureInfo) before calling */
    uint32_t state;       /* KILN_RENDER_TEXTURE_WAITING .. _UNAVAILABLE */
    uint32_t reason;      /* KILN_RENDER_TEXTURE_* reason */
    uint32_t width, height;
    uint32_t format;      /* VkFormat of the pixels (the swapchain's at the last capture); 0 before the first */
    uint32_t flags;       /* KILN_RENDER_TEXTURE_PENDING / _REPEATING / _COVERED / _PIXELS */
    uint32_t refusal;     /* the last texture_capture's refusal (0: accepted) */
    uint64_t captures;    /* captures completed into it */
    uint64_t frame;       /* the overlay frame (kiln.ui present count) of the last completed capture */
    char detail[128];     /* why, in words, NUL-terminated; "" when nothing is wrong */
} KilnRenderTextureInfo;  /* 176 bytes */

typedef struct KilnRenderTextureStatus {
    uint32_t size;        /* set to sizeof(KilnRenderTextureStatus) before calling */
    uint32_t available;   /* 1: textures and captures work now; 0: detail says why (pending until the overlay draws) */
    uint32_t live;        /* live textures, all owners */
    uint32_t pending;     /* captures waiting for an overlay frame */
    uint64_t bytes;       /* GPU and read-back memory the live textures hold */
    uint64_t captures;    /* captures recorded since start */
    uint64_t deferred;    /* frames in which a waiting capture was put off by the budget */
    char detail[128];
} KilnRenderTextureStatus; /* 168 bytes */

/* ---- world faces (v7, since 0.2.0-dev.32.16) ----
 * A face batch is a set of flat four-sided faces in the world (voxel sides, building previews, area marks), each a
 * parallelogram with its own colour and alpha, drawn translucent by Kiln's overlay at every overlay frame while the batch
 * lives. Unlike the drawing calls above, the faces can be tested against the game's scene depth: a face behind terrain, a
 * wall or a character is hidden (or dimmed: occluded_alpha), one in front is drawn over the picture.
 * Depth: the game's scene depth is read where its upscaler pass reads it (FSR 3, DLSS/DLAA or the game's third upscaler
 * kind: sigdb feature ui.world_faces.depth, docs/kiln/render.md "World faces"). The first batch that asks for depth
 * installs, on demand, Kiln's links on that pass (PassRecord and the render command executor): after the game's pass,
 * kiln.render declares the depth texture with the use the game's FSR 3 branch gives it, flushes the barriers and writes a
 * command of its own into the pass's command stream; when the game executes it, the depth is copied into a Kiln image.
 * Nothing is installed for a player whose mods never ask. With anti-aliasing that does not upscale (no upscaler pass), on
 * a build whose feature is off, or before the first frame there is no depth: depth_mode decides (TESTED: not drawn;
 * TESTED_OR_PLAIN: drawn untested; PLAIN: never tested). faces_status says whether this frame had depth and why not.
 * Drawing: in Kiln's overlay render pass, before ImGui's draw lists (under every kiln.render drawing and Kiln window),
 * colours as the overlay writes them (like the drawing calls' colours), alpha blended, no depth written: faces of
 * one batch are drawn in their order, batches in the frame plan's order (below).
 * Budget per overlay frame: 131,072 faces in all. Batches are taken by priority (higher first), then the older first; a
 * batch the budget cuts draws its first faces only (why_not BUDGET). The highest priority is drawn last (on top). A batch
 * whose bounds are outside the view or behind the camera is skipped whole (OUT_OF_VIEW).
 * Limits: 131,072 faces in a batch; 64 live batches and 262,144 faces per owner; 512 batches and 524,288 faces in all.
 * Lifetime: owner-scoped like render textures. faces_release ends one, faces_clear ends an owner's and forgets them, the
 * owner's retirement ends all of its; a batch also ends when the client world it was made in stops or another starts
 * (one made with no world takes the next). Ended handles answer faces_info (ENDED) until the owner's faces_clear.
 * Threads: every face function on any thread. */
/* KilnRenderFaceBatch.flags */
enum {
    KILN_RENDER_FACES_HIDDEN = 1u,    /* kept but not drawn */
    KILN_RENDER_FACES_CULL_BACK = 2u, /* a face is drawn only from its front: the side cross(edge_u, edge_v) points to */
};
/* KilnRenderFaceBatch.depth_mode */
enum {
    KILN_RENDER_DEPTH_TESTED = 0,         /* tested against the scene depth; not drawn in a frame without depth */
    KILN_RENDER_DEPTH_TESTED_OR_PLAIN = 1,/* tested when the frame has depth, else drawn untested */
    KILN_RENDER_DEPTH_PLAIN = 2,          /* never tested: drawn over the picture like the drawing calls */
};
/* KilnRenderFaceInfo.state */
enum {
    KILN_RENDER_FACES_LIVE = 0,        /* drawn at each overlay frame (why_not says what the last one did) */
    KILN_RENDER_FACES_ENDED = 1,       /* terminal: released, its owner retired, the world changed */
    KILN_RENDER_FACES_FAILED = 2,      /* terminal: refused at creation (a limit) */
    KILN_RENDER_FACES_UNAVAILABLE = 3, /* no world faces here (a server, the overlay off): detail says why */
};
/* KilnRenderFaceInfo.reason and .refusal */
enum {
    KILN_RENDER_FACES_OK = 0,
    KILN_RENDER_FACES_NO_BACKEND = 1,  /* a dedicated server or a process without Kiln's overlay */
    KILN_RENDER_FACES_OVERLAY_OFF = 2, /* Kiln's overlay does not draw with Vulkan in this session */
    KILN_RENDER_FACES_RELEASED = 3,    /* ENDED: faces_release or faces_clear */
    KILN_RENDER_FACES_OWNER = 4,       /* ENDED: the owner retired (its mod unloaded) */
    KILN_RENDER_FACES_WORLD = 5,       /* ENDED: the client world it was made in stopped, or another started */
    KILN_RENDER_FACES_OWNER_LIMIT = 6, /* FAILED: the owner holds 64 live batches already */
    KILN_RENDER_FACES_TOTAL_LIMIT = 7, /* FAILED: 512 live batches exist */
    KILN_RENDER_FACES_FACE_LIMIT = 8,  /* FAILED (or faces_set's refusal): over 262,144 faces for the owner or 524,288 in all */
};
/* KilnRenderFaceInfo.why_not: what the last overlay frame did with the batch */
enum {
    KILN_RENDER_FACES_SHOWN_ALL = 0,         /* every face went to the GPU (back faces CULL_BACK drops count as drawn) */
    KILN_RENDER_FACES_SHOWN_WAITING = 1,     /* no overlay frame since it was made */
    KILN_RENDER_FACES_SHOWN_HIDDEN = 2,      /* the HIDDEN flag */
    KILN_RENDER_FACES_SHOWN_EMPTY = 3,       /* no faces */
    KILN_RENDER_FACES_SHOWN_OUT_OF_VIEW = 4, /* its bounds are outside the view */
    KILN_RENDER_FACES_SHOWN_BUDGET = 5,      /* the frame's face budget cut some or all of it */
    KILN_RENDER_FACES_SHOWN_NO_DEPTH = 6,    /* TESTED and the frame had no scene depth */
    KILN_RENDER_FACES_SHOWN_NO_CAMERA = 7,   /* no camera this frame (feature render.camera, a menu) */
    KILN_RENDER_FACES_SHOWN_ENDED = 8,       /* not live */
    KILN_RENDER_FACES_SHOWN_GPU = 9,         /* its GPU buffer could not be made (memory); tried again next frame */
};

typedef struct KilnRenderFace {
    float corner[3]; /* metres, relative to the batch's origin */
    float edge_u[3]; /* the face is corner + a * edge_u + b * edge_v for a, b in 0..1 (metres) */
    float edge_v[3];
    uint32_t rgba;   /* 0xRRGGBBAA */
} KilnRenderFace;    /* 40 bytes; every value finite, each coordinate within 65,536 m of the origin */

typedef struct KilnRenderFaceBatch {
    uint32_t size;           /* sizeof(KilnRenderFaceBatch) */
    uint32_t flags;          /* KILN_RENDER_FACES_HIDDEN / _CULL_BACK */
    double origin[3];        /* world metres; the faces are relative to it (finite, within 1e9 m) */
    uint32_t depth_mode;     /* KILN_RENDER_DEPTH_* */
    float occluded_alpha;    /* 0..1: the share of a face's alpha kept where the scene covers it (0: hidden) */
    float depth_bias;        /* 0..1000 m a face may lie behind the scene and still count as in front */
    float depth_bias_rel;    /* 0..1: plus this share of the face's distance (0.002: 2 mm per metre) */
    int32_t priority;        /* the frame budget's order: higher first; also drawn later (on top) */
    uint32_t reserved[3];    /* 0 */
} KilnRenderFaceBatch;       /* 64 bytes */

typedef struct KilnRenderFaceInfo {
    uint32_t size;        /* set to sizeof(KilnRenderFaceInfo) before calling */
    uint32_t state;       /* KILN_RENDER_FACES_LIVE .. _UNAVAILABLE */
    uint32_t reason;      /* KILN_RENDER_FACES_* reason (0 while live) */
    uint32_t refusal;     /* the last faces_set's refusal (FACE_LIMIT), 0 after one that was taken */
    uint32_t faces;       /* faces in the batch (0 once ended) */
    uint32_t drawn;       /* faces drawn in the last overlay frame */
    uint32_t why_not;     /* KILN_RENDER_FACES_SHOWN_*: why fewer than all */
    uint32_t tested;      /* 1: the last frame's faces were tested against the scene depth */
    uint32_t version;     /* faces_set and faces_options calls taken */
    uint32_t reserved;
    uint64_t frame;       /* the overlay frame (kiln.ui present count) that last drew some of it; 0: none yet */
    char detail[128];     /* why, in words, NUL-terminated; "" when nothing is wrong */
} KilnRenderFaceInfo;     /* 176 bytes */

typedef struct KilnRenderFacesStatus {
    uint32_t size;          /* set to sizeof(KilnRenderFacesStatus) before calling */
    uint32_t available;     /* 1: batches draw (the overlay draws with Vulkan); 0: detail says why */
    uint32_t depth;         /* 1: the depth tap works on this build (feature ui.world_faces.depth, its checks) */
    uint32_t depth_live;    /* 1: the last overlay frame had that frame's scene depth */
    uint32_t batches;       /* live batches, all owners */
    uint32_t faces;         /* faces in them */
    uint32_t drawn;         /* faces drawn in the last overlay frame */
    uint32_t budget;        /* faces per overlay frame (131,072) */
    uint32_t depth_width, depth_height; /* the last depth copy's size (the game's render size) */
    uint64_t depth_frames;  /* depth copies made */
    uint64_t frames;        /* overlay frames that drew faces */
    char detail[128];       /* why batches do not draw; "" when they do */
    char depth_detail[128]; /* why the last frame had no depth (or the tap is off); "" when it had */
} KilnRenderFacesStatus;    /* 312 bytes */

/* ---- the GPU frame clock (v8, since 0.2.0-dev.32.17) ----
 * The game's own frame counters on its graphics device, read (never written) wherever this is called: which frame the
 * game's renderer builds now, which it handed to the GPU last, and up to which one the GPU has finished. A mod that
 * draws through the game's own UI images (a native widget image it fills itself) stamps each image with `next` in every
 * frame that draws it, and may overwrite or reuse it once `completed` has reached that stamp: every GPU command of the
 * frame the stamp names has finished then. These are the numbers the game's own fence wait keeps (BeginFrame waits
 * for a frame slot's last frame before it reuses that slot), not a guess such as frames_in_flight + 2.
 *  - next: the frame the game's renderer builds now; work queued for the GPU now (a draw, an image upload) belongs to
 *    it. submitted: the last frame handed to the GPU (next - 1 once a frame was submitted). completed: every frame up
 *    to and including this one has finished on the GPU. completed <= submitted <= next; all three only grow.
 *  - frames_in_flight: how many frames the GPU may work on at once (the game's frame slots; 2 on the builds measured).
 *  - When a replaced image shows: an upload through the game's own image upload lands in the frame being built (`next`
 *    at the time) and the game orders it after every earlier frame's GPU work, so a draw recorded in an earlier frame
 *    never sees the new pixels, but every draw recorded in the frame the upload lands in and in every later frame does.
 *    Replace an image only when no draw with its old meaning is recorded in that frame or later (stamp every frame that
 *    draws it). That upload discards the image's old contents first: upload whole images. Kiln never calls it; see
 *    docs/kiln/render.md "GPU frame clock" for what it does when the game runs out of upload memory.
 *  - available 0: no numbers (all zero) and detail says why: the sigdb feature render.gpu_frames off on this build,
 *    the character preview's frame link (the way Kiln finds the game's graphics device) not in, no frame recorded yet,
 *    or the device not as Kiln measured it (then the feature is lowered for the session). A dedicated server has no
 *    kiln.render at all (the service lookup gives NULL; the row render.gpu_frames says wrong-side there). Any thread;
 *    cheap and lock-free (a few reads of the game's memory, no lock of Kiln's or the game's). next is 0 while not
 *    available: stamp only with an available clock (the game's first frame is 1, so completed 0 means none finished).
 */
typedef struct KilnRenderGpuFrames {
    uint32_t size;             /* set to sizeof(KilnRenderGpuFrames) before calling */
    uint32_t available;        /* 1: the numbers below are the game's own; 0: detail says why (the numbers are 0) */
    uint64_t next;             /* the frame the game's renderer builds now (stamp each use of an image with it) */
    uint64_t submitted;        /* the last frame handed to the GPU */
    uint64_t completed;        /* every frame up to this one has finished on the GPU */
    uint32_t frames_in_flight; /* frames the GPU may work on at once */
    uint32_t reserved;         /* 0 */
    char detail[128];          /* why, in words, NUL-terminated; "" when available */
} KilnRenderGpuFrames;         /* 168 bytes */

typedef struct KilnRenderApi {
    KilnServiceHeader header; /* { sizeof(KilnRenderApi), KILN_RENDER_VERSION } */
    KilnResult(KILN_CALL* status)(KilnRenderStatus* out);

    /* ---- frames ---- */
    KilnResult(KILN_CALL* acquire_frames)(KilnOwner owner, KilnHandle* out);
    KilnResult(KILN_CALL* release)(KilnHandle handle);

    /* ---- camera (any thread) ----
     * camera: KILN_ERR_UNAVAILABLE when feature render.camera is off (out->available = 0, the rest zero).
     * world_to_screen: pixels of a world point with the latest camera on a screen of width x height (0 = the swapchain's
     *   size). out = {x, y, depth (metres along the view)}. Returns false when the camera is not valid or the point is
     *   behind the near plane (out still holds the projection then, mirrored: do not draw it). */
    KilnResult(KILN_CALL* camera)(KilnRenderCamera* out);
    bool(KILN_CALL* world_to_screen)(const double world[3], float width, float height, float out[3]);

    /* ---- drawing (inside a kiln.ui frame callback; pixels; colours 0xRRGGBBAA) ---- */
    void(KILN_CALL* line)(float x0, float y0, float x1, float y1, uint32_t rgba, float thickness);
    void(KILN_CALL* rect)(float x0, float y0, float x1, float y1, uint32_t rgba, float rounding, float thickness, int32_t filled);
    /* segments 0 = automatic */
    void(KILN_CALL* circle)(float x, float y, float radius, uint32_t rgba, int32_t segments, float thickness, int32_t filled);
    void(KILN_CALL* triangle)(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t rgba, float thickness, int32_t filled);
    /* xy = count pairs; filled draws a convex polygon */
    void(KILN_CALL* polyline)(const float* xy, uint32_t count, uint32_t rgba, float thickness, int32_t closed, int32_t filled);
    /* size 0 = the default font size; flags KILN_RENDER_TEXT_* */
    void(KILN_CALL* text)(float x, float y, uint32_t rgba, float size, uint32_t flags, KilnStr text);
    void(KILN_CALL* text_size)(KilnStr text, float size, float* width, float* height);
    /* an image from kiln.ui image_load, stretched over the rectangle; uv 0..1; tint 0xFFFFFFFF = as is */
    void(KILN_CALL* image)(KilnHandle image, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, uint32_t tint);

    /* ---- outlines (v2, since 0.2.0-dev.30.3; check header.size, see "Outlines" above; any thread) ----
     * outline: a new request (out = its handle). KILN_ERR_UNAVAILABLE: a server, feature ui.world_outline off, kiln.world
     *   without client-world wraps, or the mechanism failed (outline_status' detail says which). KILN_ERR_INVALID_ARGUMENT:
     *   owner 0, entity 0, opts NULL or short, alpha 0, an unknown flag, reserved not 0. KILN_ERR_BUFFER_TOO_SMALL: the
     *   owner holds 1024 live requests already. flags: PULSE, THROUGH_WALLS (v3 and later) and NO_SHAPES (v9 and later); a core
     *   older than a flag's version refuses it.
     * outline_info: a request's state (also after it ended, until the owner's next outline_clear or 4096 newer ended
     *   requests). KILN_ERR_NOT_FOUND: an unknown handle.
     * outline_remove: ends one request (its entity's group is given back at the next client step). KILN_ERR_NOT_FOUND.
     * outline_clear: ends every request of the owner (a mod's unload calls it); KILN_OK also when it had none.
     * outline_status: counts and why it is off. */
    KilnResult(KILN_CALL* outline)(KilnOwner owner, KilnEntity entity, const KilnRenderOutline* opts, KilnHandle* out);
    KilnResult(KILN_CALL* outline_info)(KilnHandle handle, KilnRenderOutlineInfo* out);
    KilnResult(KILN_CALL* outline_remove)(KilnHandle handle);
    KilnResult(KILN_CALL* outline_clear)(KilnOwner owner);
    KilnResult(KILN_CALL* outline_status)(KilnRenderOutlineStatus* out);

    /* ---- styled text (v4, since 0.2.0-dev.32.2; inside a frame callback) ----
     * Check header.size >= offsetof(KilnRenderApi, text_styled) + sizeof(void*) before using this tail.
     * text: NUL-terminated UTF-8. size_units <= 0 selects the style's default; the size is the font's em, as the game
     * sizes its text: units * min(viewport_width / 1920, viewport_height / 1080) pixels per em, without Kiln's dpi_scale.
     * PLAYER_NAME and HINT use the bundle's small size; TITLE uses caps_xlarge; the others use the stored style size.
     * Only CENTER_X, CENTER_Y and RIGHT are used (RIGHT wins). The style supplies regular/bold game face, uppercase
     * (ASCII + Latin-1 letters), tracking, fill, shadow and outline. Shadow is drawn first at its scaled offset, then
     * eight outline copies at +/-1 px including diagonals, then fill. Outline thickness is a 1 px approximation
     * independent of the stored outlineSize; italic is not supported. Inactive properties use plain defaults.
     * NONE, unknown or unreadable style: existing text(x,y,white,size_units,0,text), without alignment or effects.
     * KILN_ERR_WRONG_THREAD outside a frame; KILN_ERR_INVALID_ARGUMENT for NULL text or non-finite x/y/size;
     * KILN_OK for an empty text or a plain fallback. */
    KilnResult(KILN_CALL* text_styled)(uint32_t style, float x, float y, const char* text, float size_units, uint32_t flags);

    /* ---- mesh shapes (v5, since 0.2.0-dev.32.13; any thread) ----
     * Check header.size >= offsetof(KilnRenderApi, outline_shape_status) + sizeof(void*) before using this tail.
     * outline_shape: the request's shape (KilnRenderOutlineShape; its state says whether there is one). head NULL: only
     *   the record (cheap: call it per frame and read the head again when model_key changes). head non-NULL: also copies
     *   the model head; KILN_ERR_BUFFER_TOO_SMALL (record filled, nothing copied) when cap < head_bytes.
     *   KILN_ERR_NOT_FOUND: an unknown handle. KILN_ERR_INVALID_ARGUMENT: out NULL or short.
     * outline_shape_status: whether mesh shapes work here, and why not. */
    KilnResult(KILN_CALL* outline_shape)(KilnHandle handle, KilnRenderOutlineShape* out, void* head, uint32_t cap);
    KilnResult(KILN_CALL* outline_shape_status)(KilnRenderShapeStatus* out);
    /* ---- v6 (since 0.2.0-dev.32.14; check header.size >= offsetof(KilnRenderApi, texture_status) + sizeof(void*)) ----
     * image_quad: inside a frame callback, a kiln.ui image (image_load, item icons, texture_image's) over any four-sided
     *   area: xy = 4 corners in pixels (x, y pairs, in order round the quad), uv = their texture coordinates (0..1). The
     *   texture is interpolated across each of the quad's two triangles (affine: split a large perspective quad into
     *   cells). NULL xy or uv, a non-finite value or an image not uploaded yet: nothing drawn.
     * texture_create: a render texture of width x height (1..4096). KILN_OK with a handle also when it is refused or there
     *   are no render textures here: texture_info says FAILED or UNAVAILABLE and why (owner 0: Kiln's own, which never
     *   retires). KILN_ERR_INVALID_ARGUMENT: out NULL, a size out of range. KILN_ERR_REVOKED: the owner is retiring.
     * texture_capture: asks for a capture (KilnRenderCapture). KILN_OK: queued (or stopped, with STOP). KILN_ERR_UNAVAILABLE:
     *   refused, texture_info's refusal says why (the reason an ended, failed or unavailable texture has; OVERLAY_OFF,
     *   UNREADABLE, FORMAT, MEMORY_LIMIT for read-back). A request replaces the texture's waiting or repeating one.
     *   KILN_ERR_INVALID_ARGUMENT: a short record, an unknown flag, reserved not 0, a rectangle outside 0..1 or empty, interval_ms out of range with REPEAT.
     *   KILN_ERR_NOT_FOUND: unknown handle.
     * texture_info: KILN_ERR_NOT_FOUND for an unknown handle; KILN_ERR_INVALID_ARGUMENT for a short record.
     * texture_image: the texture's kiln.ui image handle (borrowed: never image_free it), drawn with image, image_ex,
     *   kiln.render image and image_quad; it draws nothing until READY. 0 once ENDED or FAILED.
     * texture_read: the last capture's read-back pixels (asked with READBACK): width * height * 4 bytes of 8-bit sRGB RGBA,
     *   rows top down, alpha 255. KILN_ERR_BUFFER_TOO_SMALL (*bytes says how many), KILN_ERR_UNAVAILABLE: none ready yet
     *   (flags has no PIXELS). bytes may be NULL.
     * texture_release: ends one (idempotent: KILN_OK again). texture_clear: ends every texture of the owner and forgets its
     *   ended handles. texture_status: counts, and why textures are off. KILN_ERR_NOT_FOUND: an unknown texture handle. */
    void(KILN_CALL* image_quad)(KilnHandle image, const float* xy, const float* uv, uint32_t tint);
    KilnResult(KILN_CALL* texture_create)(KilnOwner owner, uint32_t width, uint32_t height, KilnHandle* out);
    KilnResult(KILN_CALL* texture_capture)(KilnHandle texture, const KilnRenderCapture* request);
    KilnResult(KILN_CALL* texture_info)(KilnHandle texture, KilnRenderTextureInfo* out);
    KilnResult(KILN_CALL* texture_image)(KilnHandle texture, KilnHandle* out_ui_image);
    KilnResult(KILN_CALL* texture_read)(KilnHandle texture, uint8_t* rgba, size_t capacity, size_t* bytes);
    KilnResult(KILN_CALL* texture_release)(KilnHandle texture);
    KilnResult(KILN_CALL* texture_clear)(KilnOwner owner);
    KilnResult(KILN_CALL* texture_status)(KilnRenderTextureStatus* out);
    /* ---- v7 (since 0.2.0-dev.32.16; check header.size >= offsetof(KilnRenderApi, faces_status) + sizeof(void*)) ----
     * faces_create: a face batch of `count` faces (0..131,072; faces may be NULL when 0) at batch->origin. KILN_OK with a
     *   handle also when it is refused or there are no world faces here: faces_info says FAILED or UNAVAILABLE and why
     *   (owner 0: Kiln's own, which never retires). KILN_ERR_INVALID_ARGUMENT: out or batch NULL, a short batch record,
     *   an unknown flag or depth mode, reserved not 0, a value out of its range, a face with a non-finite value or one
     *   beyond 65,536 m of the origin, count over 131,072. KILN_ERR_REVOKED: the owner is retiring.
     * faces_set: replaces all of a live batch's faces (count 0 empties it). KILN_ERR_UNAVAILABLE: over the owner's or the
     *   total face limit (the old faces stay; faces_info's refusal is FACE_LIMIT) or the batch is not live.
     * faces_options: replaces a live batch's flags, origin, depth mode, bias and priority (moving or hiding it costs
     *   no face copy). KILN_ERR_UNAVAILABLE: not live.
     * faces_info: KILN_ERR_INVALID_ARGUMENT for a short record.
     * faces_release: ends one (idempotent). faces_clear: ends every batch of the owner and forgets them all.
     * faces_set, faces_options, faces_info, faces_release: KILN_ERR_NOT_FOUND for an unknown handle (or one faces_clear forgot).
     * faces_status: counts, the budget, and why faces or depth are off; KILN_ERR_INVALID_ARGUMENT for a short record. */
    KilnResult(KILN_CALL* faces_create)(KilnOwner owner, const KilnRenderFaceBatch* batch, const KilnRenderFace* faces,
                                        uint32_t count, KilnHandle* out);
    KilnResult(KILN_CALL* faces_set)(KilnHandle batch, const KilnRenderFace* faces, uint32_t count);
    KilnResult(KILN_CALL* faces_options)(KilnHandle batch, const KilnRenderFaceBatch* options);
    KilnResult(KILN_CALL* faces_info)(KilnHandle batch, KilnRenderFaceInfo* out);
    KilnResult(KILN_CALL* faces_release)(KilnHandle batch);
    KilnResult(KILN_CALL* faces_clear)(KilnOwner owner);
    KilnResult(KILN_CALL* faces_status)(KilnRenderFacesStatus* out);
    /* ---- v8 (since 0.2.0-dev.32.17; check header.size >= offsetof(KilnRenderApi, gpu_frames) + sizeof(void*)) ----
     * gpu_frames: the GPU frame clock (KilnRenderGpuFrames above). KILN_OK with available 1 or 0 (detail says why);
     *   KILN_ERR_INVALID_ARGUMENT: out NULL or out->size short. Any thread. */
    KilnResult(KILN_CALL* gpu_frames)(KilnRenderGpuFrames* out);
} KilnRenderApi;

#ifdef __cplusplus
static_assert(sizeof(KilnRenderOutline) == 24, "KilnRenderOutline is 24 bytes");
static_assert(offsetof(KilnRenderOutlineInfo, position_ok) == 24 && sizeof(KilnRenderOutlineInfo) == 56,
              "KilnRenderOutlineInfo: 24 bytes through merged, the position appended (56)");
static_assert(sizeof(KilnRenderOutlineStatus) == 208, "KilnRenderOutlineStatus is 208 bytes");
static_assert(offsetof(KilnRenderApi, image) == 104, "v1 ends with image at 104 (112 bytes)");
static_assert(offsetof(KilnRenderApi, outline) == 112, "v2 outlines are appended at 112");
static_assert(offsetof(KilnRenderApi, outline_status) == 144, "v2/v3 end at 152 bytes");
static_assert(offsetof(KilnRenderApi, text_styled) == 152, "v4 styled text is appended at 152");
static_assert(sizeof(KilnRenderOutlineShape) == 80, "KilnRenderOutlineShape is 80 bytes");
static_assert(sizeof(KilnRenderShapeStatus) == 184, "KilnRenderShapeStatus is 184 bytes");
static_assert(offsetof(KilnRenderApi, outline_shape) == 160, "v5 mesh shapes are appended at 160");
static_assert(offsetof(KilnRenderApi, outline_shape_status) == 168, "v5 ends at 176 bytes");
static_assert(offsetof(KilnRenderApi, image_quad) == 176, "v6 image_quad and render textures are appended at 176");
static_assert(offsetof(KilnRenderApi, texture_status) == 240, "kiln.render v6 ends at 248 bytes");
static_assert(offsetof(KilnRenderApi, faces_create) == 248 && offsetof(KilnRenderApi, faces_status) == 296,
              "kiln.render v7 world faces are appended at 248 (v7 ends at 304 bytes)");
static_assert(offsetof(KilnRenderApi, gpu_frames) == 304 && sizeof(KilnRenderApi) == 312,
              "kiln.render v8's GPU frame clock is appended at 304 (312 bytes)");
static_assert(offsetof(KilnRenderGpuFrames, next) == 8 && offsetof(KilnRenderGpuFrames, frames_in_flight) == 32 &&
              offsetof(KilnRenderGpuFrames, detail) == 40 && sizeof(KilnRenderGpuFrames) == 168,
              "KilnRenderGpuFrames is 168 bytes");
static_assert(sizeof(KilnRenderFace) == 40, "KilnRenderFace is 40 bytes");
static_assert(offsetof(KilnRenderFaceBatch, origin) == 8 && offsetof(KilnRenderFaceBatch, depth_mode) == 32 &&
              offsetof(KilnRenderFaceBatch, priority) == 48 && sizeof(KilnRenderFaceBatch) == 64, "KilnRenderFaceBatch is 64 bytes");
static_assert(offsetof(KilnRenderFaceInfo, frame) == 40 && offsetof(KilnRenderFaceInfo, detail) == 48 &&
              sizeof(KilnRenderFaceInfo) == 176, "KilnRenderFaceInfo is 176 bytes");
static_assert(offsetof(KilnRenderFacesStatus, depth_frames) == 40 && offsetof(KilnRenderFacesStatus, detail) == 56 &&
              offsetof(KilnRenderFacesStatus, depth_detail) == 184 && sizeof(KilnRenderFacesStatus) == 312,
              "KilnRenderFacesStatus is 312 bytes");
static_assert(sizeof(KilnRenderCapture) == 32, "KilnRenderCapture is 32 bytes");
static_assert(offsetof(KilnRenderTextureInfo, captures) == 32 && offsetof(KilnRenderTextureInfo, detail) == 48 &&
              sizeof(KilnRenderTextureInfo) == 176, "KilnRenderTextureInfo is 176 bytes");
static_assert(offsetof(KilnRenderTextureStatus, bytes) == 16 && offsetof(KilnRenderTextureStatus, detail) == 40 &&
              sizeof(KilnRenderTextureStatus) == 168, "KilnRenderTextureStatus is 168 bytes");
#endif

#ifdef __cplusplus
}
#endif
#endif
