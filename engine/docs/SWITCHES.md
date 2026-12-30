Nightwatch's own environment switches; visy's are documented in `engine/docs/party/DEBUG_SWITCHES.md`.
The launcher sets most of these, so players normally never need to set them by hand.

## Ray tracing

| Name | What it does | Values and default | Where read |
|---|---|---|---|
| `BB_RT_BOUNCE_MOTION` | Uses object motion vectors for ray traced bounce history. | 0/1; default off | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_ssgi.cpp:128` |
| `BB_RT_CAMERA_MAP` | Enables the ray tracing camera map. | 0/1; default on | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rt_shadow.cpp:47` |
| `BB_RT_CUTOUT` | Allows sun rays through animated cut-outs. | 0/1; default on | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rt_shadow.cpp:54` |
| `BB_RT_CUTOUT_LAMPS` | Allows lamp rays through animated cut-outs. | 0/1; default off | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rt_shadow.cpp:55` |
| `BB_RT_EVICT_HOLD` | Holds ray tracing entries from eviction above a memory threshold. | numeric; default (unclear) | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rt_shadow.cpp:58` |
| `BB_RT_FREE_OFF_THREAD` | Frees released scene data on another thread. | 0/1; default off | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rt_shadow.cpp:57` |
| `BB_RT_KEEP_PREVIOUS` | Keeps previous ray tracing mesh data. | 0/1; default on | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rt_shadow.cpp:52` |
| `BB_RT_LAMPS_EXACT` | (unclear) | (unclear); default (unclear) | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rt_shadow.cpp:59` |
| `BB_RT_LAMP_REUSE` | (unclear) | (unclear); default (unclear) | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rt_shadow.cpp:60` |
| `BB_RT_NEW_BUDGET` | Limits new ray tracing entries per frame. | integer; default (unclear) | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rt_shadow.cpp:228` |
| `BB_RT_PERSISTENT_SCENE` | Keeps still scene meshes in a persistent scene. | 0/1; default on | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rt_shadow.cpp:51` |
| `BB_RT_POOL` | Allocates ray tracing geometry in pool chunks. | 0/1; default on | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rt_shadow.cpp:49` |
| `BB_RT_RIGID` | Enables rigid mesh motion tracking. | 0/1; default on | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rt_shadow.cpp:53` |
| `BB_RT_SCENE_MB` | Sets the ray tracing scene memory size. | integer MB; default (unclear) | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rt_shadow.cpp:227` |
| `BB_RT_SETUP_WORKER` | Runs ray tracing mesh setup on a worker. | 0/1; default on | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rt_shadow.cpp:56` |
| `BB_RT_SHADOW_RAYS` | Sets the ray tracing shadow ray count. | integer; default (unclear) | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rt_shadow.cpp:230` |

## Renderer and upscaler

| Name | What it does | Values and default | Where read |
|---|---|---|---|
| `BB_CSM_RATE` | Draws the sun's far shadow cascades (2 and 3) at most this many times a second, one a frame, and at once when the camera turns about 2 degrees, moves 0.5 m, or the light, splits or atlas change. Turns itself off for the run (log line "Sun shadow cadence") when an assumption fails; not used with ray traced lighting. For measuring: picture and gain not judged yet. | Hz, e.g. 60; default unset / 0 = every frame, as the game | `engine/gpu/shim/engine/csm_cadence.cpp` |
| `BB_COMPILE_LOG` | Names each shader and pipeline built after start-up with its cache-miss reason (visy 0.8.3). | 1 enables; default off | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_pipeline_cache.cpp:598` |
| `BB_BIND_PACE` | Blocks of the game's data move between VRAM and the game's memory once the GPU is done with them, their sparse binds on a queue of their own; blocks in use share one bind on the graphics queue every so many ms. Without it every bind empties the GPU for about half a millisecond (over 1000 in the 30 s after an area load). The log counts them every 30 s (`Arena binds`). | ms (100 is what was tried); default 0 (off) | `engine/gpu/shadps4/video_core/buffer_cache/bind_pace_rules.h` |
| `BB_BIND_VERIFY` | Diagnostic: every block that moved is read back through the arena by the first submission that sees its new place and compared with the game's memory (`Arena bind check`). | 1 enables, 2 reads the block beside it (the check must fail); default off | `engine/gpu/shadps4/video_core/buffer_cache/buffer_cache.cpp` |
| `BB_SCENE_CLEAR` | With `live_resolution=1` and an upscaler: a clear of a scene target no longer copies the reduced image into the full one first, and clears the reduced one too instead of copying the cleared image back (about 13 copies a frame; +5.7 % FPS on an RTX 5060). | 0 disables; default on | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_scene_resolution.cpp` |
| `BB_HEADLESS_DRAWS` | With `BB_HEADLESS=1`: the hidden run records and submits its graphics draws too (nothing is presented), for counts and validation. | 1 enables; default off | `engine/gpu/shim/bbport_headless.h` |
| `BB_OBJECT_MOTION_FACE` | Faces get their own motion vectors: the small-skeleton gate also hashes the world matrix, the shared face palette counts as a skeleton (visy 0.8.3, issue #42). | 0 disables; default on | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_object_motion.cpp:101` |
| `BB_OBJECT_MOTION_PACKED` | The object motion target is RG32UI, 8 bytes a pixel: the vector as two half floats, the exact depth. Set it before the start; each setting compiles its own motion pixel shaders. | 0 restores RGBA32F, 16 bytes; default on | `engine/gpu/shadps4/shader_recompiler/runtime_info.h` |
| `BB_OBJECT_MOTION_PLAIN_STORES` | Motion vertex shaders store a position with one 16-byte store. Set it before the start; each setting compiles its own motion vertex shaders. | 0 restores four atomic exchanges; default on | `engine/gpu/shadps4/shader_recompiler/runtime_info.h` |
| `BB_OBJECT_MOTION_NARROW_BARRIERS` | Barriers on the object motion target wait only for its last use. | 0: they wait for all commands; default on | `engine/gpu/shadps4/video_core/renderer_vulkan/motion_target.h` |
| `BB_SFX_QUANT` | Under the Live FPS clock, the game's effects step in whole 1/60 s with the rest carried (visy 0.8.3, #39: Ebrietas's effects above 60 FPS). | 0 disables; default on | `engine/gpu/shim/engine/live_clock.cpp:469` |
| `BB_LOADING_FPS` | The frame rate fast loading (`BB_FAST_LOADING=1`) holds loading screens at. A load takes a set number of frames, so it sets much of a load's length. The log's `Loading:` lines name the pace. | 30..240; default 120 with Live FPS, else 30 (the player's frame limit still holds) | `engine/gpu/shim/engine/loading_rules.h` |
| `BB_LOADING_UNPACED` | Fast loading holds no frame rate at all: game time can run ahead of the clock. | 1; default off | `engine/gpu/shim/engine/loading_rules.h` |
| `BB_FRAMERATE_REMOTE` | Above 30 FPS, other players' hunters and the enemies another PC runs get their walk / run / sprint class by each update's own step, not the game's fixed x 30 (at 105 FPS a run counted as a walk). This PC's animation only, nothing is sent. | 0 disables; default on | `engine/gpu/shim/engine/remote_speed.cpp` |
| `BB_REMOTE_SPEED_LOG` | Diagnostic: once a second, for each other player's hunter and each moving enemy another PC runs, the frame's step, its movement and the speed class (still, walk, run, sprint) by the game's x 30 and by the step. 2: also a `Remote track:` line per update (character, clock in s, the update's step, x y z before it, the movement, the class held; an enemy's is the stick of its last update). Reads only. | 1 or 2 enables; default off | `engine/gpu/shim/engine/remote_speed.cpp` |
| `BB_REMO_PREROLL` | Under the Live FPS clock, the hidden ticks before a cutscene's cut step the game's 1/30 s, so the picture does not freeze there (BB Vulkan ed582ba6b). | 0 disables; default on | `engine/gpu/shim/engine/live_clock.cpp` |
| `BB_DLSS_CLEAN_COLOR` | Enables clean color output handling for DLSS. | 0/1; default off | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_temporal_upscaler.cpp:1507` |
| `BB_DLSS_PRESET_RULES` | Applies the DLSS preset rules table. | 0 disables; otherwise enabled; default on | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_dlss.cpp:192` |
| `BB_EYE_ADAPT` | Eye adaptation follows each frame's length, the console's pace above 30 FPS (droogie/bbhost fc0f72148). | 0 disables; default on | `engine/gpu/shim/engine/eye_adapt.cpp` |
| `BB_FOG_SCALE_COPY` | Controls copying scaled fog into the game's table. | 0/1; default on | `engine/gpu/shim/engine/graphics.cpp:251` |
| `BB_SSR_JITTER` | Gives the matrices of the game's screen-space reflections (also with Improved reflections and pixel blocks) the jitter of the upscaler or TAA, which the depth and the last picture they read carry. Only with `effect_ssr` on. | 0/1; default on; 0 = the game's matrices | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.cpp` (rule: `ssr_jitter.h`) |
| `BB_JITTER_SPRITES` | (unclear) | (unclear); default (unclear) | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.cpp:2275` |
| `BB_MOTION_INCUMBENCY` | Selects which draws retain motion history. | 0 selects old first-come behavior; default new behavior | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_object_motion.cpp:163` |
| `BB_OCCLUSION_BATCH` | Reads occlusion query results once per batch. | 0/1; default off | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_occlusion.cpp:167` |
| `BB_PARTICLE_MASK` | Small particles (snow, ash, sparks) an upscaler averages away go back into the picture (`particle_mask` in bbport.ini; `docs/upscaler.md`). | 0/1, -1 = on under TAA and FSR 4; default -1 | `engine/gpu/shim/bbport_settings.cpp` |
| `BB_POINT_FOG_STEADY` | Uses steady lamp fog behavior. | 0/1; default on | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_volumetric_light.cpp:557` |
| `BB_SUBMIT_FAIL_STOP` | Stops on submit failures. | 0 disables except device loss; default on | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_scheduler.cpp:47` |
| `BB_UI_SMOOTH` | Selects UI texture sampling mode. | unset/other = smooth; 0 = game sampling; 2 = additive draws too; default smooth | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.cpp:4818` |
| `BB_UI_SMOOTH_LOG` | Logs UI smoothing details. | path/value (unclear); default off | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.cpp:4820` |
| `BB_UPSCALER_HISTORY_CUT` | Resets upscaler history on a camera cut. | 0 disables; default on | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_temporal_upscaler.cpp:64` |
| `BB_UPSCALER_SKIPS` | Enables upscaler handling of skipped frames. | 0/1; default off | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_temporal_upscaler.cpp:71` |
| `BB_VOLUMETRIC_STEADY` | Uses steady sunlight color behavior. | 0/1; default on | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_volumetric_light.cpp:372` |
| `BB_ZONE_BLEND` | Whole-number graphics parameters (colour table, blur samples, environment map, shadow light) keep their value while the game blends between light zones; its own blend cuts 2.9999998 to 2 on single frames, so a value both zones share flashed (BB Vulkan d4e383155). Different values blend as the game does. | 0 = the game's; default on | `engine/gpu/shim/engine/zone_blend.cpp` |

## Memory

| Name | What it does | Values and default | Where read |
|---|---|---|---|
| `BB_AUTO_HALF_MAX_MB` | Texture quality Auto halves textures on cards with at most this much memory (visy 0.8.3 vram083). | MiB; default 4352 (0 never halves) | `engine/gpu/shadps4/video_core/texture_cache/texture_cache.cpp:239` |
| `BB_IMAGE_OOM_RETRY` | A new image that finds no device memory after the texture collector's rounds is made in host-visible memory (visy 0.8.3, Mrsuss60 32892b5a). | 0 disables; default on | `engine/gpu/shadps4/video_core/texture_cache/image.cpp:210` |
| `BB_GAME_HEAPS` | Controls enlarged game heaps. | 0 disables; 1 forces; unset automatic; default automatic | `engine/start/patches.cpp:478` |
| `BB_GC_DRIVER_LEVEL` | Changes the texture cache's driver memory accounting policy. | 0 disables; default enabled | `engine/gpu/shadps4/video_core/texture_cache/texture_cache.cpp:1972` |
| `BB_GUEST_PRELOAD` | Imports the game's memory chunks for the GPU ahead of first use while free RAM stays above max(3 GiB, a quarter of the RAM). | 0 disables (first use only, as 0.3.4 beta 3); default enabled | `engine/gpu/shim/bbport_guest_memory_win.cpp` |
| `BB_SUN_SHADOW_HEAP` | Controls the heap size for the sun shadow atlas. | 0 uses game's atlas size; default enlarged | `engine/start/patches.cpp:1215` |

## Co-op

| Name | What it does | Values and default | Where read |
|---|---|---|---|
| `BB_ENEMY_SWEEP` | Runs an enemy trace sweep using distance, angle and duration lists. | `dists=...;angles=...;secs=...` with optional orbit/start; default off | `engine/gpu/shim/party/party_enemy_trace.inc:67` |
| `BB_ENEMY_TRACE` | Selects an entity for per-frame CSV tracing. | entity; default off | `engine/gpu/shim/party/party_enemy_trace.inc:53` |
| `BB_ENEMY_TRACE_FILE` | Chooses the enemy trace CSV path. | path; default (unclear) | `engine/gpu/shim/party/party_enemy_trace.inc:54` |
| `BB_PARTY_PICKUP_REGION` | 0 keeps the own region's area-boss pickup rule. | 0 disables override; default on | `engine/gpu/shim/party/party_b2.cpp:11290` |
| `BB_PARTY_TEST_OWN_FLAGS` | Sets listed event flags in a guest's own world once it is up. | comma-separated IDs; default unset | `engine/gpu/shim/party/party_b2.cpp:11323` |

## Mods

| Name | What it does | Values and default | Where read |
|---|---|---|---|
| `BB_MOD_MODELS` | Holds the count of enabled mods that replace models or textures. | integer count; default 0 | `engine/start/patches.cpp:1063` |
| `BB_MOD_MODEL_HEAPS` | Controls enlarged graphics heaps for model mods. | 0 disables; otherwise enabled when model count is positive; default enabled | `engine/start/patches.cpp:1062` |

## Launcher/start

| Name | What it does | Values and default | Where read |
|---|---|---|---|
| `BB_CONFIG` | Selects the settings INI path. | path; default launcher-provided | `engine/gpu/shim/bbport_settings.cpp:125` |
| `BB_OUT_DIR` | Selects the output directory used by party runtime files. | path; default derived by code | `engine/gpu/shim/party/party_runtime.cpp:282` |
| `BB_ITEM_KEYS` | The keys and controller buttons for quick items 1-6 and personal effects 1-6 (`bind.` / `pad.` `quick_item_1` .., `personal_effect_1` .. in bbport.ini, none by default; `item_keys_use=1`: a quick item key also uses the item). | 0 disables; default on | `engine/gpu/shim/input/item_keys.cpp` |
| `BB_REBIRTH_ASSETS` | The folder with Rebirth's prepared talk scripts (the Doll's, the Altar of Despair's); set by the starter. | path; default unset | `engine/gpu/shim/engine/rebirth.cpp` |
| `BB_SETTINGS_SCREEN` | Chooses the port Settings screen; 0 uses the game's System list. | 0/other; default on | `engine/gpu/shim/bbport_settings_screen.cpp:911` |
| `BB_USER_NAME` | Supplies the online ID fallback name. | text; default `Hunter` | `engine/gpu/shim/net/bbnet_glue.cpp:78` |
| `BB_VBLANK_RELEARN` | Allows refresh-rate behavior to be relearned after variation. | 0 keeps variable for session; default enabled | `engine/gpu/shim/lantern_pacing.cpp:158` |

## Test aids

| Name | What it does | Values and default | Where read |
|---|---|---|---|
| `BB_AUTO_HUD_TEST` | Schedules HUD test actions after the world is up. | action list with seconds; default unset | `engine/gpu/shim/party/auto_hud.cpp:235` |
| `BB_CHALICE_GLYPH_BROWSER` | Enables the chalice glyph browser setting. | 0/1; default off | `engine/gpu/shim/bbport_settings.cpp:61` |
| `BB_DRIVER_CACHE_SAVE` | Controls saving the driver pipeline cache. | 0 disables; otherwise enabled; default (unclear) | `engine/gpu/shadps4/video_core/renderer_vulkan/vk_pipeline_cache.cpp:632` |
| `BB_ITEM_KEYS_TEST` | Presses item keys on a schedule and logs the selection and the counts: `3:setquick2=1230x5,6:quick2,8:use=1,9:setpersonal1=1510x3,12:personal1` (seconds since the hunter first took buttons). | action list; default unset | `engine/gpu/shim/input/item_keys.cpp` |
| `BB_READBACK_LOG` | Writes a log of GPU buffer readbacks to the given path. | path; default off | `engine/gpu/shadps4/video_core/buffer_cache/buffer_cache.cpp:138` |
| `BB_FACEGEN_GUARD` | Skips a FaceGenMan face job whose part data was released (crash at guest +0x18562dc; visy 0.8.3). | 0 disables; default on | `engine/gpu/shim/bbport_crash_guards.cpp:1068` |
| `BB_FACEGEN_LOCK` | A face job's removal waits for FaceGenMan's worker instead of only trying its lock (+0x184b921; visy 0.8.3). | 0 disables; default on | `engine/gpu/shim/bbport_crash_guards.cpp:1067` |
| `BB_SMOOTH_MENUS` | The game's menus, area titles and boss banners blended between their 30 poses a second (shown up to 1/30 s later); wins over bbport.ini `smooth_menus` (launcher Display, Insert menu Live FPS). Needs `BB_SF_MOVIE_LOCK`. | 0/1; default off | `engine/gpu/shim/bbport_settings.cpp`, `bbport_smooth_menus.cpp` |
| `BB_SMOOTH_MENUS_LOG` | Smooth menus: counts every 10 s, and each change of a movie whose lock another thread has. | 1 enables; default off | `engine/gpu/shim/bbport_smooth_menus.cpp` |
| `BB_SF_HUD_FIRST_LOCK` | A new HUD's first update after a loading screen takes its movie's lock too (the wrapper read from the movie's handle; bbhost e6ec6fa14); logs "Stability: sf lock: a new HUD's first update runs under its movie's lock". Needs `BB_SF_MOVIE_LOCK`. | 0 disables; default on | `engine/gpu/shim/bbport_crash_guards.cpp` |
| `BB_SF_MESH_GUARD` | Skips a UI mesh fill into a dynamic buffer the game got no memory for (guest +0x10b3406, and the converting branch of its batch loop at +0x11df72; NW-618899b, NW-a08f4da, NW-4838380); logs "Stability: sf mesh: fill into ... skipped". | 0 disables; default on | `engine/gpu/shim/bbport_crash_guards.cpp:875` |
| `BB_ARENA_GUARD` | Drops a render command for the frame when the frame arena had no memory for it (guest +0x21d5b35 and +0x2199303; the host crash at +0x2199310; visy 231a0965f); logs "Stability: render command ... dropped". | 0 disables; default on | `engine/gpu/shim/bbport_crash_guards.cpp:1291` |
| `BB_ARENA_FAIL_TEST` | Every N-th pass of the +0x2199303 guard drops its command as if the arena had returned NULL (visy 231a0965f). | N; default off | `engine/gpu/shim/bbport_crash_guards.cpp:1216` |
| `BB_NAV_FACES` | A navigation face table that grows (guest +0x1dca85d, +0x1dca8d5) keeps its old block for at least 8 frames and 250 ms, so an enemy reading it beside the growth never meets freed memory (crash at +0x25ae555 just after a load; bbhost 885afb407); logs "Nav faces: ...". | 0/off disables; default on | `engine/gpu/shim/bbport_nav_faces.cpp` |
| `BB_POOL_GUARD` | The graphics block pool's release lists are followed under its lock before the game walks them (guest +0x26aa860); one that runs into a cycle, on which the render thread would hang for good, is set aside and logged with its blocks (bbhost c86bf5919). Freeze and stuck loading reports get a `Pool guard:` line that says whether a walk is running. | 0 disables, the release order too; default on | `engine/gpu/shim/bbport_pool_guard.cpp` |
| `BB_POOL_RELEASE_ORDER` | The game's four releases store a block's state before they put it on its list, not after (bbhost 2a7a1fa8a). | 0 keeps the game's order; default on | `engine/gpu/shim/bbport_pool_guard.cpp` |
| `BB_POOL_GUARD_TEST` | Test aid: the N-th walk finds its longest list closed on itself. | number; default off | `engine/gpu/shim/bbport_pool_guard.cpp` |
