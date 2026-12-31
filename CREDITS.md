# Credits

Nightwatch Co-op stands on a lot of other people's work. The short list is in the [README](README.md#credits); this is the full one, with what each part is and where it came from.

| | |
|---|---|
| Seamless co-op | [visy/bloodborne_pc_windows_port](https://github.com/visy/bloodborne_pc_windows_port), v0.8.3 (`bd16fe3f4`) |
| **Lantern Engine by Awaken (https://github.com/Awakenchan/LanternEngine)** | the engine and launcher this project started from. Nightwatch Co-op is a modified version, not an official Lantern Engine release |
| Optional lighting (ambient occlusion, indirect lighting, contact and soft sun shadows, improved reflections, deeper surfaces, volumetric sunlight, fog around lamps, point light shadows), shadow resolution choices and motion blur quality | [fromsoftserve/BBFSS](https://github.com/fromsoftserve/BBFSS) by fromsoftserve, by way of Lantern Engine |
| Save editor: | [Noxde/Bloodborne-save-editor](https://github.com/Noxde/Bloodborne-save-editor) by Noxde |
| The map: its generator, drawing, art and controls | [Hunter's Atlas](https://github.com/MikeTat1988/HuntersAtlas) by MikeTat1988 |
| Engine starting point | [DarkIzuku/bloodborne_pc](https://github.com/DarkIzuku/bloodborne_pc) (built on [bbport](https://github.com/deadinside28/bloodborne_pc) and [shadPS4](https://github.com/shadps4-emu/shadPS4)) |
| Party hardening (0.8.3): per-type link frame size limits, a name no longer taking a kept slot from another address, a kick also banning the token and public address, the host's cheat watch (report only), the hook-site table and its eboot check, `coop_check.py`, the support-report upload and its receiver, fuzz targets, game datagram admission by source | CLS_AMG (BBSC), in visy's 0.8.3 |
| The host's cheat watch (idea, limits and wording, cut down to the vitals a peer-to-peer host receives) | the Yharnam Together team (shadNet, GPL-2.0-or-later), credited by CLS_AMG |
| Image allocation that finds no device memory: unused textures released and the allocation tried again (0.8.3) | Mrsuss60, from [bloodborne_pc_windows_port](https://github.com/Mrsuss60/bloodborne_pc_windows_port) 32892b5a (GPL-2.0-or-later) |
| Older CPU support (AMD FX, Intel 2nd/3rd generation Core) | the translation plan and its checks from [Supermedo/bloodborne_pc](https://github.com/Supermedo/bloodborne_pc), with the CPU part of T0ug's Ivy Bridge work there, as integrated by visy (GPL-2.0-or-later) |
| Renderer crash fixes | adapted from [AwesomeObserver](https://github.com/AwesomeObserver/bloodborne_pc) and [deadinside28](https://github.com/deadinside28/bloodborne_pc) |
| Game patches: 60 FPS, camera and engine patches | Kyo, yogesh1239, Lance McDonald, illusion, emoose, auser1337 |
| Server for the game's original online mode (its code is in the engine but not used: co-op here is peer to peer) | [droogie/bbhost](https://github.com/droogie/bbhost) |
| Fixes for faults in the game's own code: the HUD taking its movie's lock, from its first update on (`7fea28ac6`, `e6ec6fa14`), and enemies reading a navigation table while it grows (`885afb407`) | found and first fixed by [droogie/bbhost](https://github.com/droogie/bbhost) (GPL-3.0-or-later) |
| Part of the shader list the first start builds (which shader variants and pipelines the game draws with; no game code) | converted from the recipes of [BB Vulkan](https://github.com/lapothecary/bloodborne-pc-vulkan) by lapothecary, `data/shader_recipes.bbrc` at cfb805186 (GPL-3.0) |
| Upscalers | FSR on Vulkan: [FireBurn/FSR-Vulkan](https://github.com/FireBurn/FSR-Vulkan) and AMD's signed FidelityFX SDK 2.4 for Vulkan (FSR 4.1.2 on Radeon, 3.1.6 elsewhere); FSR 4.1.1 on NVIDIA and Intel: [fsr4vk](https://github.com/dvj5411/fsr4vk); DLSS: NVIDIA DLSS SDK |
| In-game Settings screen (the tabbed Settings book from the pause menu: Display, Sound, Enhancements, Controls with key and gamepad remapping, Party, System) | [zarok-lazarus](https://github.com/zarok-lazarus) |
| Libraries | [LibAtrac9](https://github.com/Thealexbarney/LibAtrac9) (sound), [Dear ImGui](https://github.com/ocornut/imgui) (in-game menu), [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB) (controller mappings), [WPF-UI](https://github.com/lepoco/wpfui) (launcher UI) |
| Playtesting | yorochi, Mal1216, Zarok, Banana U Pidžami and visy: thank you! |
| Video | Zarok, for helping make the [YouTube video](https://www.youtube.com/watch?v=bYavrI0ca94) |

Licenses: see the [README](README.md#license), [LICENSE](LICENSE) and [NOTICE](NOTICE).
