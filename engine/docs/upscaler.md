# Temporal upscaling and frame generation — frame analysis and plan

## FSR through AMD's FSR SDK 2.4 (upscaler=fsr, 2026-10-29)

`upscaler=fsr` / `BB_UPSCALER=fsr` runs AMD's own signed Vulkan upscaler from the FSR SDK 2.4.0
(`vk_fsr_sdk.cpp`). It is the single FSR entry of the Windows launcher and the default of the
shipped `lantern.ini`; saved `fsr3` and `fsr4` become `fsr` when the Graphics page opens, and so
does `fsr411` on AMD GPUs.

**What runs where.** The SDK chooses the version and the model by itself; the engine creates the
context without a version override, so the newest version the GPU supports is taken:

| GPU | What the SDK runs |
|---|---|
| Radeon RX 9000 (RDNA 4) | FSR 4.1.2, FP8 model |
| Radeon RX 6000 / 7000 (RDNA 2 / 3), Ryzen AI Max 300/400 | FSR 4.1.2, INT8 model |
| Ryzen AI 300/400, Z2 A, Z2 Extreme | FSR 4.1.2, lightweight INT8 model |
| Radeon RX 5000 (RDNA 1) and older, NVIDIA, Intel | FSR 3.1.6 |

The log names what was chosen: `Upscaler: AMD FSR SDK upscaler versions for this GPU: ...` (every
version the SDK offers on this device) and `Upscaler: FSR <version> (AMD FSR SDK 2.4), output WxH`
(the one in use). On AMD drivers that ship their own FSR provider (Adrenalin 26.10.1 and newer) the
SDK loader itself takes the driver's newer version when there is one, so the engine no longer looks
for the driver's `amdvkffx64.dll` (`vk_amd_ffx_driver.cpp`, the `LANTERN_FSR_AMD_DRIVER` switch and
the launcher's "FSR 4 from the AMD driver" card are gone).

**Files.** `engine/fsr_sdk/amd_fidelityfx_loader_vk.dll` (1.0.2.4555) and
`amd_fidelityfx_upscaler_vk.dll` (4.1.2.4555), unchanged from the SDK's `Kits/FidelityFX/signedbin`
at tag v2.4.0, signed by AMD; `SOURCE.txt` records the commit and hashes. `BB_FSR_SDK_DIR`
overrides the folder (`bb-start` sets it to `enginesr_sdk`); `BB_FSR_SDK=0` hides the files. The
SDK's frame generation DLL `amd_fidelityfx_framegeneration_vk.dll` (4.0.2.4555, same tag, signed
by AMD) ships beside them for the SDK's frame generation (`vk_fsr_framegen.cpp`, from Lantern
a4b92fcc6). The menus have one FSR frame generation entry (`frame_gen=fsr3`): it runs the SDK's on a
Radeon RX 9000 with Windows 11 (FSR 4 frame generation; `FsrFgRules::SdkAtStart`) and the built-in
FSR 3.1 one elsewhere, where the SDK's would be FSR 3.1 too. `frame_gen=fsr`, set in bbport.ini by
hand, runs the SDK's on any GPU. Anti-Lag 2 is not taken.

**License.** The DLLs come under AMD's binary redistribution license
(`fsr_sdk/LICENSE-AMD-FSR-SDK.md`): binary redistribution is allowed, its copyright notice,
permission notice and disclaimers must ship with them, and reverse engineering, decompilation and
disassembly are not permitted. The engine loads them at run time as separate programs, as it does
NVIDIA's DLSS and Streamline, and contains none of their code. The ABI structures in
`vk_fsr_sdk.cpp` and `vk_fsr_framegen.cpp` follow the SDK's public MIT headers (`ffx_api.h`,
`ffx_api_vk.h`, `ffx_upscale.h`, `ffx_framegeneration.h`, `ffx_api_framegeneration_vk.h`).

**Integration.** The same inputs as the other frame upscalers (`Fsr4Upscaler::Frame`): HDR scene
colour RGBA16F, depth D32S8 read through its depth aspect (standard depth, near = 0), motion vectors
in render pixels, the jitter offset, auto exposure from the menu. The context is created with the
SDK's version descriptor (`FFX_UPSCALER_VERSION` 4.1.2) and the current Vulkan backend descriptor
(`FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK`), on a worker thread: FSR 3.1 is shown until it is
ready (`BB_FSR_SDK_ASYNC=0` creates it on the render thread). The SDK picks the model by the
render/output ratio, so the presets' render sizes stay the engine's own and the "Sharper motion
(FSR 4)" switch does not apply. At most three frames are in flight for its descriptors.
Device features it may use are requested only when the files are present:
`shaderStorageImageReadWithoutFormat`, runtime descriptor arrays and variable descriptor counts
(each only where the GPU has it); FP8 cooperative matrices, INT8 dot products, FP16/INT8 storage
and subgroup size control are enabled already for the other upscalers.

**Fallbacks.** No SDK files, a non-Windows build or a GPU without
`shaderStorageImageWriteWithoutFormat`/`synchronization2`: `fsr` becomes the built-in FSR 3.1
before the first frame, and the menu says why. A failed context or dispatch: FSR 3.1 for the rest of
the session (choosing FSR again in the menu retries). FSR 4.1.1 through fsr4vk that fails falls
back to `fsr` when the SDK is there.

**fsr4vk stays experimental for NVIDIA and Intel.** The SDK gives them only FSR 3.1.6, so the
launcher keeps "FSR 4.1.1 (fsr4vk, experimental)" there; on AMD the entry is hidden (the SDK's own
FSR 4.1.2 is better and needs no driver fix). FSR 1 (`host_passes/fsr_pass.cpp`) is unchanged.

**Linux.** The SDK is Windows-only. The Linux launcher keeps FSR 3.1, the built-in FSR 4 v07 model
(`fsr4_shaders`) and the FSR 4.1.1 replay (`fsr4_411`), and maps `fsr` to `fsr4`. The Windows
release no longer ships `enginesr4_shaders` (33 MB); the folder stays in `package-template` for
the Linux package.

**Not verified yet.** Built only; not run on hardware in this change. To check per GPU family
before a release: RX 9000 (FP8), RX 6000/7000 (INT8, the first tester has an RX 6650 XT), an RDNA 1
card (expects 3.1.6), a Ryzen APU (lightweight INT8), NVIDIA and Intel (3.1.6), each with
the Vulkan validation layer on (`VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`), plus a package with `fsr_sdk` removed (expects the
FSR 3.1 fallback and the launcher hint).

## Native TAA and missing FSR 4 assets (2026-10-01)

`upscaler=taa` / `BB_UPSCALER=taa` is a separate native-resolution temporal AA
mode, available live in the launcher and overlay. It uses the existing jitter and
camera/object motion vectors, reprojection, depth rejection and 3×3 neighborhood
clipping in one compute pass with two ping-pong RGBA16F histories. History stores
depth in alpha; the scene's original alpha is preserved by the HDR merge. HUD is
composed afterwards and never enters history. Output changes and AA/provider
changes reset history. TAA uses Native AA dimensions while preserving the saved
FSR preset, and does not allocate an FSR context or execute an FSR model/RCAS.
It still adds GPU work compared with disabling temporal AA; native 4K raster cost
also remains. The explicit `BB_RENDER_RES` compatibility path must be unset.

FSR Native AA is not a fast pass-through: it renders at the output resolution and
also executes the temporal reconstruction (including the model for FSR 4) and
optional sharpening. It can therefore be slower than no AA at the same output.

FSR 4.1.1 assets have separate 1080p/2160p tiers and standard/Ultra models:
`t1080_m0`, `t1080_m1`, `t2160_m0`, `t2160_m1`. Outputs above 1080p need the 2160
tier, irrespective of the preset. A missing `t2160_m0/spd.spv` means missing
assets, not a GPU feature failure. These assets are not bundled: build the full
set with `tools/fsr4cap/build_assets.sh` and put it in `BB_FSR411_DIR` or the
packaged data directory's `fsr4_411`. Fatal asset failures now select FSR 3.1 in
the live settings, so the menu shows the active provider, retains the error, and
allows retrying FSR 4 after changing the output/installing assets.

`taa-shader-test` checks real SPIR-V output for accumulation, clipping, depth
disocclusion, invalid history and out-of-frame motion on Vulkan (Lavapipe works).
`out/taa-appimage-build.log` records these checks, settings round trips and 64
Python tests. `out/taa-live-validation.log` and `out/taa-appimage-validation.log`
check TAA at 1080p/720p/1440p/4K, TAA ↔ FSR 3, and a missing 2160-tier FSR 4.1.1
model in one gameplay process, including output captures and camera movement.
`out/taa-launcher-validation.log` checks actual GTK controls and saved settings.
TAA has not yet been tested on the tester's GTX 1060.

## Particle mask: snow, ash and sparks under an upscaler (2026-12-22)

`particle_mask=1` / `BB_PARTICLE_MASK=1`, live in the overlay as "Keep small particles". The default, -1, turns
it on under TAA and FSR 4. Snow light in Cainhurst against no upscaler: TAA 34 -> 77 %, FSR 4 85 -> 98 %, DLSS
66 -> 69 % (noise); not measured under FSR 3.1. After bbhost 6b4b168e2, 72944e571 and 824655276.

A flake lands on new pixels every frame. TAA finds the background in the history there, the 3x3 box around the
flake contains that background too, so nothing is clipped, and the frame weighs 2 % (15 % in fast motion).

1. At the frame's first particle draw (`particle_mask.h`: a geometry shader's draw, or a blended patch draw, into
   the scene colour) the scene is copied, into the reactive mask's own copy.
2. Before the post-processing combine pass `particle_mask.comp` marks small spots that gained light since the copy.
   Fog, haze and light shafts gain light all round a pixel and stay out, as does a fog's edge at a silhouette.
3. TAA, FSR 4: the give-back pass (`fsr4_reactive.comp`) puts light the output lost at marked pixels back from
   this frame, after TAA's sharpening and never into the history. FSR 3.1 takes the mask as its reactive mask, DLSS as its
   bias mask. In native 16-bit HDR only TAA and FSR 3.1 use it, as with `reactive`.

Cost a frame, only while particles are drawn: one scene copy and one mask pass; under TAA and FSR 4 one more pass.
Nothing with it off or without an upscaler. `reactive=1` under FSR or DLSS wins (its mask covers the particles).

Not covered: particles darker than what is behind them, and spots wider than about four pixels (their middle fills
the 3x3 box, so TAA keeps it).

## Startup patch is the default again for outputs other than 1080p (2026-10-02)

The live path below made the Steam Deck and a GTX 1060 + 4-core Haswell drop to 7–8 FPS
(release 0.1 AppImage: 40–50 FPS on the Deck). With guest allocations at 1920×1080 the game's
post-processing stays at 1080p even for 720p output, guest compute passes resolve scene proxies
back to 1080p every frame (RX 7800 XT, 720p FSR 3 Performance on 4 cores: 826 vs 576
draws/frame, 185 vs 210 FPS), and on GPUs without shader stencil export every depth/stencil
copy took nine draws.

- `run.sh` again patches the game's render size for outputs other than 1080p (as in 0.1) and
  marks it with `BB_AUTO_RENDER_RES=1`, so an in-game restart recomputes it. Preset and output
  changes then need a restart (the menu offers it). `BB_LIVE_RES=1` selects the live path.
  1080p output and TAA keep the live path.
- Depth/stencil scene proxies need `VK_EXT_shader_stencil_export` again; without it these
  targets stay native (as in 0.1). `BB_SCENE_STENCIL_BITS=1` still forces the portable
  resampler for tests.

## Live resolution changes (2026-10-01)

The in-game output selector now resizes 720p/1080p/1440p/2160p host targets at a
display-pass boundary. Presets use `output / scale`, including raster sizes above
1080p (4K Quality: 2560×1440; Native AA: 3840×2160). Guest allocations stay at
1920×1080; `run.sh` no longer inserts a resolution patch for normal output choices.
The explicit `BB_RENDER_RES` compatibility override is retained.

`SceneTargets` resolves and retires old proxies before changing size. FSR resources
and history are rebuilt for the new input/output, with completion waits for both
FSR 3 and FSR 4. The 1080p path keeps HDR reconstruction before game post;
other outputs reconstruct tonemapped scene proxies at the first Scaleform pass,
then draw HUD/menu geometry into the output-size target. The display buffer is
resized too. Movie shader identification prevents a native-size fullscreen post
pass from being mistaken for UI.

Guest compute passes retain their native dispatch sizes and can resolve proxies
back to 1080p. This change does not scale every post-processing pass; performance
and intermediate detail can differ from the old startup-patched render sizes.

Verification: `out/dev/live-resolution-summary.log` switches output, preset and FSR
off/on in one PID. `BB_PRESENT_DUMP_TRIGGER` captures the completed host display
buffer (including HUD) into `BB_DUMP_DIR`. Captures confirm actual 720p/1440p/2160p
buffers. `scene-resolution-test` covers color/depth/stencil round trips through
proxies both smaller and larger than the guest allocation. `BB_PRESET_FILE` accepts
`preset [output-index [upscaler-index]]` for scripted menu-equivalent changes.

Frame analyzer: `BB_CAPTURE_TRIGGER=<file> BB_CAPTURE_DIR=<dir>`; creating the file records
the next frame (boundary: the pass writing a display buffer) — passes, targets, shaders,
sampled textures, and the first 1 KiB of bound constants for small passes and first draws.

## Bloodborne's frame (1920x1080, Hunter's Dream / Nightmare)

| Passes | What |
|---|---|
| first pass of a frame | copy of the previous UI target into the display buffer (sRGB) |
| shadow | 4096x4096 D32 depth |
| G-buffer | 6 targets 1920x1080 (RGBA8 x3, sRGB albedo, B10G11R11, RGBA16F) + D32S8 depth |
| lighting | light volumes into two B10G11R11 targets |
| scene color | RGBA16F 1920x1080, also forward/transparent draws and effects |
| volumetric fog | compute, reads linear depth (R32F 1920x1080) and composites into scene color |
| half-res effects | RGBA8 960x540 with half-res depth |
| post | combine/bloom pyramid in RGBA16F / B10G11R11 |
| tonemap | into RGBA8 1920x1080 (the UI target) |
| game AA | ping-pong RGBA8 1920x1080 after tonemap (to be skipped when upscaling) |
| UI | stencil-masked draws over the same RGBA8 target |

There is no velocity buffer, also with the camera moving: motion vectors are computed.

## Scene constants (864 bytes, bound by most passes)

Signature: `[0]=3000 (far) [1]=1/3000 [4]=1920 [5]=1080 [6]=1/1920 [7]=1/1080`.

| Floats | Meaning |
|---|---|
| 8–19 | view matrix, 3x4 rows (rotation + translation); the only block that changes with the camera |
| 36–51 | inverse projection (0.700285 = 1/1.42799, 0.39391 = 1/2.53865) |
| 52, 57, 62, 63 | projection (rows 52–67), D3D depth 0..1: x 1.42799, y 2.53865, z 1.00002 / -0.0500679 (near 0.05, far 3000) |
| 112–175 | shadow cascade matrices |
| 180–191 | inverse view (camera to world), 3x4 (176–179: 2, 8, 15, 0) |

The previous frame's matrices are not there; the port keeps them itself.

## Plan

1. Find the scene constants every frame (signature), keep the previous view/projection.
2. Camera motion vectors: compute pass from depth and current/previous matrices into an
   RG16F target; debug view to check them. Object motion later (vertex shader replay with the
   previous frame's constants through the recompiler).
3. Jitter: sub-pixel offset of clip-space positions in the scene passes (recompiler).
4. Upscaler at the scene color stage (before post and UI): FSR 3.1 first (open, native Vulkan,
   also frame generation), then DLSS (native on Linux), XeSS/XeFG and OptiScaler through a
   loader for their Windows DLLs.

## Status

- Camera motion vectors: verified by reprojecting the previous frame (`BB_DEBUG_MOTION=1`,
  toggles 1<<22 reprojected frame, 1<<23 error map): static geometry matches.
- FSR 3.1 (`BB_UPSCALER=fsr3`, FireBurn/FSR-Vulkan submodule): scene color before the
  post-processing combine (compute shader 9a9cf8a9), 1:1, RGB written back (the game keeps data
  in the alpha). Toggle 1<<24 switches it off at run time.
- Jitter: viewport offset of scene geometry (drawn with the scene depth, not full-screen
  quads), Halton(2,3) 8 phases; sign checked by sharpness (correct 255, flipped 208, off 271 —
  1:1 jitter trades high-frequency aliasing for a slightly softer image). Toggle 1<<25 off.
- Frame-to-frame difference while standing still: ~33% lower with FSR.
- Missing: motion of animated objects (characters, cloth, foliage), reactive/transparency
  masks for particles and fog, render-resolution scaling, frame generation.

## 2026-10-01: FSR 4 при выводе 1440p/2160p не работал (мерцание и дрожание)

Видео `video_2026-10-01_03-58-59.mp4` (вывод 3840x2160, FSR 4 Performance): мерцание и дрожание
всех объектов. Причина — апскейлер в этом режиме вообще не выполнялся, а jitter оставался
включённым: на экран шёл растянутый кадр сцены, каждый кадр сдвинутый на свою фазу Halton.

1. Проход UI опознавался по точному размеру цели `BB_RENDER_RES` (1916x1078), а игра выделяет
   цели с выровненной высотой (1916x1080; в константах сцены тоже 1916x1080). `RunScaled` не
   вызывался ни разу (в логе не было `UI: native composition`). Теперь допускается выравнивание
   до 8 пикселей (`RenderTarget`), а размер сцены для FSR берётся из констант сцены
   (`CameraMotion::RenderSize`, `SceneSize`).
2. После этого FSR 4 падал с `external image registration failed (-1000069000)`: `RunScaled`
   создавал новые image view каждый кадр, а реестр FSR 4 вмещает восемь. Теперь те же
   `CachedView`, что и в пути Native AA.

Проверка дампом (`BB_DUMP_TRIGGER=<файл> BB_DUMP_DIR=<каталог>`, `BB_DUMP_FRAMES`, по умолчанию 8:
вход FSR, векторы движения и выход, raw): при неподвижной камере PSNR соседних кадров выхода
~45 дБ против ~28 дБ у входа с jitter; при повороте камеры и ходьбе шлейфов нет. FPS в этом
режиме ~107 вместо ~220 — раньше FSR 4 просто не выполнялся.

Осталось: спрайты (по 4 индекса) в цвет сцены со сценической глубиной — свечения, огоньки —
по-прежнему не сдвигаются jitter (правило «≤ 6 индексов = полноэкранный проход»).

## 2026-10-01: FSR 4 быстрее — проход post (2.9 → 0.8 мс в 4K)

Замеры: `BB_FSR4_PROFILE=1` (время каждого прохода FSR 4, патч провайдера в субмодуле,
см. форк FSR-Vulkan), бенчмарк вне игры `out/gpu/fsr4-bench` (`ninja -C out/gpu
fsr4-bench`; `--stats` — регистры и инструкции от RADV). 4K Balanced (2260x1272 → 3840x2160),
RX 7800 XT: весь FSR 4 — 5.8 мс, из них **post 2.5–2.9 мс** (не нейросеть: последние слои,
pixel shuffle 2x2 и смешивание с историей), 12 проходов модели — 2.4 мс, pre 0.55.

Причина: каждый поток считает блок 2x2 выходных пикселей и пишет их по одному в три образа
(рекуррентное состояние, история, выход) — каждая инструкция записи волны пишет пиксели через
один. Убрав любую из трёх записей, проход ускорялся в 1.3–4 раза при том же коде.

Решение: `tools/fsr4_optimize.sh` декомпилирует post (spirv-cross), `tools/fsr4_post_lds.pl`
собирает блок 16x16 рабочей группы в shared memory и пишет сплошными строками, glslang
компилирует обратно в `fsr4_shaders/opt/`; `vk_fsr4.cpp` берёт его оттуда (`BB_FSR4_OPT=0` —
оригинал). Две тонкости, найденные сравнением выходов:
- spirv-cross переводит знаковую распаковку int8 (`OpBitcast` в `i8vec4`) как `unpack8(uint)`
  (беззнаковую) — без исправления результат совсем другой (PSNR 17 дБ);
- значения в shared memory должны оставаться float: half из shared memory компилятор
  превращает в 16-битную запись, а она иначе округляет в unorm8.

`tools/fsr4_verify.sh` сравнивает оригинал и оптимизированный post для всех пресетов при выводе
1080p/1440p/4K на псевдослучайных входах: 1440p и 4K — побитово одинаково; post 4K 2.1–3.5 →
0.81–0.87 мс, 1440p 1.2–1.5 → 0.36–0.38 мс, 1080p 0.37–0.69 → 0.20–0.22 мс. В игре (4K
Balanced): FSR 4 5.8 → 4.0 мс, кадр GPU 13.1 → ~11.6 мс; дальше FPS упирается в CPU (поток
GPU-команд ждёт копии гостевой памяти, «host copies» ~20%).

Найдено попутно: **оригинальный FSR 4 на уровне 1080 (вывод 1920x1080) недетерминирован** — от
запуска к запуску на одинаковых входах меняется полоса у левого края (столбцы 0–132), то есть
где-то гонка или чтение неинициализированной памяти в модели/провайдере. При выводе 1080p это
может давать мерцание у левого края кадра. Не исследовано.

Маска реактивности при FSR 4 больше не считается (FSR 4 её не принимает).

### Что ещё проверено (там же, 4K Balanced)

- **A/B в одном процессе** (`ab.sh`, бит 24 — FSR выключен, UI-копия без апскейла): 86.5 FPS с
  FSR 4 против 87.7 без него. После оптимизации post кадр упирается в CPU (поток GPU-команд,
  ожидание копий гостевой памяти), а не в GPU. Async compute для FSR (перекрыть его с началом
  следующего кадра) дал бы не больше этого ~1% — отложено до ускорения CPU-части; к тому же он
  требует переставлять команды UI и вывода кадра N после работы кадра N+1.
- **WMMA (`VK_KHR_cooperative_matrix`, RADV на RDNA3 поддерживает)**: прототип прохода 1
  модели (остаточный блок 16 каналов: 3x3 16→16, 1x1 16→32 ReLU, 1x1 32→16) — 0.85 мс в первом
  варианте, 0.49 мс со словной раскладкой в shared memory, против 0.30 мс у исходного dot4.
  Арифметика на WMMA заняла бы ~0.1 мс, но при 16 каналах выкладка тайлов, эпилоги через shared
  memory и занятость (6 волн/SIMD, предел по LDS) съедают выигрыш. Потолок — около 1 мс на
  все 12 проходов при тонкой ручной переработке каждого; не начато.
- `RADV_PERFTEST=cswave32` (wave32 для compute): FSR 4 медленнее, 4.2 → 5.4 мс.
- Проход pre (0.54 мс) запись не ограничивает (0.50 мс без записи).

## 2026-10-01: мерцание FSR 4 у левого края при выводе 1080p — гонка в проходе 11 модели

Недетерминизм уровня 1080 (см. выше) — ошибка в шейдере модели v07, проход 11 (декодер,
1/4 → 1/2 разрешения). Каждый поток — пиксель входа 1/4 разрешения и пишет блок 2x2 выхода
1/2 разрешения. Диспатч округляет ширину до 64 потоков, а потоки за шириной входа не
останавливаются: на уровне 1080 (вход 480 в ширину) потоки 480..511 пишут пиксели выхода
960..1023, то есть первые пиксели следующей строки (строка любого тензора — 15360 байт), и
гоняются с их настоящими авторами. При выводе 4K ширина 960 делится на 64, ошибки нет.

`tools/fsr4_pass11_guard.pl` добавляет ранний выход для потоков за границей (размер берётся из
проверки соседей самого прохода); `tools/fsr4_optimize.sh` собирает его в `fsr4_shaders/opt`
для всех пресетов вместе с post; `vk_fsr4.cpp` и бенчмарк берут из `opt/` любой проход.
`tools/fsr4_verify.sh`: 1440p/4K — побитово как оригинал (защита там не срабатывает); 1080p —
одинаковый результат от запуска к запуску, отличия от оригинала после первого кадра только в
бывшей полосе у левого края.

Найдено при этом: spirv-cross переводит все знаковые распаковки int8 (`OpBitcast` в `v4char`)
как беззнаковый `unpack8(uint)`; в pass 11 их девять разных форм. Исправление общее для
скриптов — `tools/Fsr4SpirvCrossFixes.pm` (все `unpack8` через знаковый помощник).

## 2026-10-01: FSR 4.1.1 — что внутри и как его запустить в Vulkan (разведка)

Источник: `amd_fidelityfx_upscaler_dx12.dll` 4.1.1.2740 из OptiScaler (`FSR4_LATEST`).
- В DLL есть провайдер `ffxProvider_FSR4_Int8` / `Fsr4Int8UpscalerModel` (версия «FSR4-i8 4.1.1»).
  1028 DXIL-контейнеров (25.7 МБ): проходы модели `fsr4_model_v07_fp8_no_scale_pass1..12` (+ `_post`),
  270 вариантов `prepass`, 144 `postpass`, `fsr_rcas_pass` и запасной FSR 3.1/2. Сжатых данных нет.
- Несмотря на «fp8» в имени, проходы модели — обычный DXIL с `dot4AddPacked` (int8 dot4), без
  расширений AMD (WMMA). Архитектура та же v07 (12 проходов), но веса и смещения не зашиты в
  шейдер, а читаются из `InitializerBuffer` (t18, typed buffer), размеры тензоров — из cbuffer
  `CsTensorSizes`, scratch — `u11`. У каждого прохода 9 вариантов: сетка зашита (уровни 1080 / 4K /
  8K: 480x270, 960x540, 1920x1080 для прохода 5) и, видимо, пресеты.
- `amdxcffx64.dll` (загрузчик 2.3.0.2913, его подгружает Proton) — те же FP8-проходы FSR 4 и ML-
  генерация кадров (`mlfi_*`), отдельной INT8-модели нет. `FSR4_INT8` 4.0.2 — это `v07_i8`, то есть
  то, что порт уже использует.
- dxil-spirv (HansKristian-Work/dxil-spirv, собирается из исходников) переводит проходы в
  корректный SPIR-V: `dxil-spirv <pass> --enable-shader-i8-dot --ssbo-uav --use-reflection-names`.

Чего не хватает для своего провайдера 4.1.1: соответствие контейнеров (пресет, уровень, проход),
содержимое `InitializerBuffer`, значения `CsTensorSizes`, перестановки prepass/postpass, константы и
размеры диспатчей. Самый надёжный путь — не разбирать x86-код провайдера, а записать один кадр:
маленькая тестовая программа на FFX API (DX12, MinGW) под Wine/Proton с vkd3d-proton, явный выбор
провайдера «FSR4-i8» через override версии, и Vulkan-слой, который пишет пайплайны (SPIR-V от
dxil-spirv), содержимое буферов и размеры диспатчей. Затем — воспроизведение своим провайдером
через тот же бенчмарк (`fsr4-bench`), с проверкой против записанного выхода.

## 2026-10-01: FSR 4.1.1 в порту (upscaler=fsr411)

Модель AMD 4.1.1 (INT8) работает нативно в Vulkan и совпадает с DLL до бита.

**Как получено.** `tools/fsr4cap/fsr4cap.exe` (C, MinGW) вызывает FidelityFX API 2.3 из
`amd_fidelityfx_loader_dx12.dll` с явной версией 4.1.1 и через подмену таблиц методов D3D12
записывает всё, что делает DLL под vkd3d-proton: пайплайны (DXIL), корневые сигнатуры,
дескрипторы, загрузки, константы, диспатчи. Кадр — 29 диспатчей: SPD авто-экспозиции, prepass,
pass0_post, проходы модели 1..12 (за каждым `_post`, обнуление рамки тензора), postpass, RCAS.
- Моделей две: m0 (Native..Performance) и m1 (Ultra Performance, соотношение 3.0), веса — 128 КБ
  (`InitializerBuffer`). Уровни: t1080 (вывод до 1920x1080), t2160 (больше, вкл. 2560x1080).
- Тензоры считаются от вывода, выровненного до 8; таблица `CsTensorSizes` (17 размеров), число
  групп и константы (MLSR как у v07, но width/height не выровнены и `inv_scale = 1 / scale`;
  SPD; RCAS) проверяются `extract.py` на 20 записях.
- dxil-spirv переводит DXIL так же, как vkd3d-proton: `--mixed-float-dot-product`
  (`VK_VALVE_shader_mixed_float_dot_product`, dot2 по half с накоплением во float) — без него
  PSNR 40 дБ вместо точного совпадения. `--class-bindings` (патч) раскладывает регистры SRV/UAV/
  CBV/сэмплеров по биндингам +0/+32/+64/+96, рантайм привязывает ресурсы по именам.
- `fsr411/fsr411.cpp` — независимое ядро на Vulkan (игра и `fsr4-bench --fsr411`).
- `verify.sh`: DLL и воспроизведение на одинаковых входах, 8 кадров — побитово одинаково для
  1080p (обе модели), 1440p, 2560x1080, 4K (обе модели). 1600x900 расходится только у правого
  края, где сама DLL недетерминирована (гонка в её шейдерах при ширине тензора не кратной 64).

**Ускорение.** postpass переписан через workgroup memory на уровне SPIR-V-ассемблера
(`postpass_lds.py`; перевод через GLSL неточен: теряются `DenormPreserve` и точная расстановка
`RelaxedPrecision`, и ещё что-то меняет результат): 2.18 → 0.95 мс в 4K, побитово как DLL.
Весь FSR 4.1.1: 1.09 мс при 1080p (1280x720), 4.2 мс при 4K Balanced. В игре (4K Balanced)
апскейлер 4.12 мс против 4.32 мс у ускоренного v07.

**Сборка ассетов** (пользователем, из своих DLL; в репозитории ничего от AMD нет):

    bash tools/fsr4cap/build_assets.sh <amd_fidelityfx_upscaler_dx12.dll 4.1.x> <amd_fidelityfx_loader_dx12.dll 2.3.x>

Нужны nix-shell (или MinGW, cmake, ninja, python3, SPIRV-Tools, umu-run), сеть для dxil-spirv и
заголовков FidelityFX SDK и Proton (GE-Proton). DLL есть, например, у OptiScaler
(`FSR4_LATEST/`) и в играх с FSR 3.1/4. Сборка с нуля даёт те же файлы; `VERIFY=1` в конце
сравнивает с DLL.

**Поправка к A/B выше («кадр упирается в CPU»).** Те замеры шли, пока 12 зависших процессов
shadPS4 занимали по ядру. На свободной системе: «host copies» 1.6%, ожидание GPU ~41% — кадр
упирается в GPU, так что async compute для FSR снова имеет смысл.
