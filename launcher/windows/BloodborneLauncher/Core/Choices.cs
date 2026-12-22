namespace BloodborneLauncher.Core
{
    /// <summary>A drop-down entry. Note is shown under the row while this entry is selected.</summary>
    public sealed record Choice(string Label, string Value, string? Note = null);

    public sealed record Effect(string Key, string Title, bool Default, string? Hint = null);

    /// <summary>Every list the launcher offers, in English, with the values bbport expects.</summary>
    public static class Choices
    {
        public static readonly Choice[] Upscalers = OperatingSystem.IsWindows()
            ? new Choice[]
            {
                new("FSR", "fsr"),
                new("FSR 3.1", "fsr3"),
                new(L.T("FSR 4.1.1 (fsr4vk, experimental)"), "fsr411"),
                new("DLSS (NVIDIA RTX)", "dlss"),
                new(L.T("TAA (native anti-aliasing)"), "taa"),
                new(L.T("Off"), "off"),
            }
            : new Choice[]
            {
                new("FSR 4", "fsr4"),
                new("FSR 4.1.1", "fsr411"),
                new("FSR 3", "fsr3"),
                new("DLSS (NVIDIA RTX)", "dlss"),
                new(L.T("TAA (native anti-aliasing)"), "taa"),
                new(L.T("Off"), "off"),
            };

        /// <summary>The upscaler value the Graphics page keeps: "fsr3" stays (FSR 3.1 is a choice on every GPU);
        /// our own FSR 4 entry is gone ("fsr4" becomes "fsr"), and "fsr411" falls back to "fsr" where fsr4vk is not offered.</summary>
        public static string? MigrateUpscaler(string? value, bool fsr411Offered) =>
            value == "fsr4" || (!fsr411Offered && value == "fsr411") ? "fsr" : value;

        /// <summary>frame_gen in bbport.ini: generated frames between the game's own (the engine's
        /// vk_frame_generation.h; DLSS through NVIDIA Streamline, vk_streamline.h). Off by default. One FSR entry
        /// ("fsr3"): the engine runs its built-in FSR 3.1 frame generation, or AMD's SDK one (engine\fsr_sdk,
        /// vk_fsr_framegen.cpp) where that gives FSR 4 frame generation: a Radeon RX 9000 on Windows 11. "fsr", the
        /// SDK on any GPU, is a bbport.ini value with no entry here.</summary>
        public static readonly Choice[] FrameGeneration =
        {
            new(L.T("Off"), "off"),
            new("FSR (2x)", "fsr3", L.T("Needs an upscaler. Not in menus, movies or with HDR output")),
            new("DLSS (NVIDIA RTX 40/50)", "dlss",
                L.T("NVIDIA's frame generation with Reflex: 2x on RTX 40, up to 6x on RTX 50. Needs an upscaler and Hardware-accelerated GPU scheduling. Applied when the game starts")),
        };

        /// <summary>frame_gen_frames: DLSS generated frames per real one (more than one: RTX 50).</summary>
        public static readonly Choice[] FrameGenFrames =
        {
            new("2x", "1", L.T("One generated frame per real one (RTX 40 and 50)")),
            new("3x", "2", L.T("RTX 50 only")),
            new("4x", "3", L.T("RTX 50 only")),
            new("5x", "4", L.T("RTX 50 only")),
            new("6x", "5", L.T("RTX 50 only")),
        };

        /// <summary>reflex: NVIDIA Reflex low latency while DLSS Frame Generation is loaded.</summary>
        public static readonly Choice[] Reflex =
        {
            new(L.T("On"), "on", L.T("Lower input lag. Always on while DLSS Frame Generation runs")),
            new(L.T("On + Boost"), "boost", L.T("Also keeps the GPU clocks up: a little lower lag, more power")),
            new(L.T("Off"), "off", L.T("Only while DLSS Frame Generation is off")),
        };

        public static readonly Choice[] Presets =
        {
            new(L.T("Native AA (no upscaling; DLAA with DLSS)"), "0"),
            new(L.T("Quality (x1.5)"), "1"),
            new(L.T("Balanced (x1.7)"), "2"),
            new(L.T("Performance (x2)"), "3"),
            new(L.T("Ultra Performance (x3)"), "4"),
            new(L.T("Custom (render scale below)"), "5"),
        };

        public static readonly Choice[] OutputResolutions =
        {
            new(L.T("1280 × 720 (Steam Deck)"), "1280x720"),
            new("1600 × 900", "1600x900"),
            new("1920 × 1080", "1920x1080"),
            new("2560 × 1440", "2560x1440"),
            new("3840 × 2160", "3840x2160"),
            // Ultrawide: the engine widens the camera to the screen (Widescreen, on by default).
            new("2560 × 1080 (21:9)", "2560x1080"),
            new("3440 × 1440 (21:9)", "3440x1440"),
            new("3840 × 1600 (24:10)", "3840x1600"),
            new("5120 × 2160 (21:9)", "5120x2160"),
            new("3840 × 1080 (32:9)", "3840x1080"),
            new("5120 × 1440 (32:9)", "5120x1440"),
            new("7680 × 2160 (32:9)", "7680x2160"),
            // Narrower than 16:9: the camera and UI made taller to fill it (Widescreen).
            new("1280 × 1024 (5:4)", "1280x1024"),
            new("1680 × 1050 (16:10)", "1680x1050"),
            new("1920 × 1200 (16:10)", "1920x1200"),
            new("2560 × 1600 (16:10)", "2560x1600"),
            // Any other display: its own size, the camera and UI widened to fill it.
            new(L.T("Display (auto)"), "auto", L.T("Your display's own resolution, whatever its shape: the picture fills the screen")),
            new(L.T("Custom"), Custom, L.T("Any width and height: set them below")),
        };

        /// <summary>The Output resolution list's entry for a size it does not name.</summary>
        public const string Custom = "custom";

        /// <summary>A size the engine takes as a custom output: 640 × 360 to 16384 × 8640, even.</summary>
        public static bool ValidCustomSize(int w, int h) => w >= 640 && h >= 360 && w <= 16384 && h <= 8640;

        /// <summary>The size an output_res value names; "auto" is the display's own (1920 × 1080
        /// when it is unknown), as the engine reads it at start (scripts/run_windows.py).</summary>
        public static (int W, int H) OutputSize(string value)
        {
            if (value == "auto")
            {
                var hw = Hardware.Detect();
                return hw.ScreenWidth >= 640 && hw.ScreenHeight >= 360
                    ? (hw.ScreenWidth & ~1, hw.ScreenHeight & ~1)
                    : (1920, 1080);
            }
            var parts = value.Split('x');
            return parts.Length == 2 && int.TryParse(parts[0], out var w) && int.TryParse(parts[1], out var h)
                ? (w, h)
                : (1920, 1080);
        }

        // Chromatic aberration, depth of field, motion blur and the game's own anti-aliasing start off:
        // the picture is clearer without them, and the upscalers anti-alias (players' advice).
        public static readonly Effect[] Effects =
        {
            new("effect_chromatic_aberration", L.T("Chromatic aberration"), false),
            new("effect_dof", L.T("Depth of field"), false),
            new("effect_motion_blur", L.T("Motion blur"), false),
            new("effect_ssao", L.T("Ambient occlusion (SSAO)"), true),
            new("effect_game_aa", L.T("Game's own anti-aliasing"), false),
            new("effect_dynamic_shadows", L.T("Shadows from dynamic lights"), true),
            new("effect_ssr", L.T("Screen-space reflections"), false, L.T("Not in the original game")),
            new("skip_intro", L.T("Skip intro videos"), false),
            new("debug_camera", L.T("Free camera"), false, L.T("Toggle with Cross + L3 / Space + Z")),
            new("debug_menu", L.T("Debug menu"), false,
                L.T("Left touchpad / Tab. Needs the adhoc folder from Nexus mod #253 (adhoc/font) in the game's dvdroot_ps4 or as a mod; without it the patch is not applied")),
            // Optional lighting (engine Effects[10..19], bbport_settings.h; all off, none in any preset).
            // Each hint: what it does, what it needs, when it applies.
            new("effect_gtao", L.T("Better ambient occlusion (GTAO)") + L.T(" (experimental)"), false,
                Hint(L.T("Replaces the game's SSAO shader"), NeedsAo, AfterRestart)),
            new("effect_modern_ssr", L.T("Improved reflections"), false,
                Hint(L.T("Cleaner screen-space reflections"), NeedsSsr, NeedsUpscaler, AfterRestart)),
            new("effect_pom_cavity", L.T("Deeper parallax surfaces"), false,
                Hint(L.T("Parallax-mapped surfaces look deeper"), AfterRestart)),
            new("effect_contact_shadows", L.T("Contact shadows"), false,
                Hint(L.T("Small shadows where objects meet the ground"), NeedsUpscaler, AtOnce)),
            new("effect_pcss", L.T("Soft sun shadows (PCSS)"), false,
                Hint(L.T("Sun shadows soften with distance from what casts them"), NeedsUpscaler, AtOnce)),
            new("effect_gi", L.T("Indirect lighting (GI)"), false,
                Hint(L.T("Light bounces between surfaces"), HeavyNote, NeedsUpscaler, AtOnce)),
            new("effect_volumetric_light", L.T("Volumetric sunlight"), false,
                Hint(L.T("Beams of sunlight through the air"), HeavyNote, NeedsUpscaler, AtOnce)),
            new("effect_point_fog", L.T("Fog around lamps"), false,
                Hint(L.T("A glow of fog around lamps and fires"), HeavyNote, NeedsUpscaler, AtOnce)),
            new("effect_point_shadows", L.T("Point light shadows") + L.T(" (experimental)"), false,
                Hint(L.T("Shadows from point lights such as lamps"), HeavyNote, NeedsUpscaler, AtOnce)),
            new("effect_ray_tracing", L.T("Ray traced lighting") + L.T(" (experimental)"), false,
                Hint(L.T("Sun, lamps and bounced light"), L.T("Needs a GPU with ray tracing"), HeavyNote, NeedsUpscaler, AfterRestart)),
        };

        /// <summary>Index of the first lighting row in <see cref="Effects"/> (engine EffectFirstLighting).</summary>
        public const int FirstLightingEffect = 10;

        /// <summary>The effect switches that are gameplay patches, not graphics: on Mods & Patches, not Graphics.</summary>
        public static bool GameplayEffect(string key) => key is "skip_intro" or "debug_camera" or "debug_menu";

        // Hint pieces, each translated on its own; a lighting row's hint is a few of them joined.
        private static string NeedsUpscaler => L.T("Needs an upscaler on");
        private static string NeedsAo => L.T("Needs Ambient occlusion on");
        private static string NeedsSsr => L.T("Needs Screen-space reflections on");
        private static string AfterRestart => L.T("Applies after a restart");
        private static string AtOnce => L.T("Applies at once");
        private static string HeavyNote => L.T("Heavy");
        public static string Hint(params string[] parts) => string.Join(". ", parts);

        /// <summary>graphics_smooth_normals: averaged normals for GTAO and indirect lighting; off by default, read at start.</summary>
        public static string SmoothNormalsHint => Hint(L.T("Less crawling occlusion and blotchy bounced light on bumpy surfaces"),
            L.T("Used by Better ambient occlusion (GTAO) and Indirect lighting (GI)"), AfterRestart);

        /// <summary>graphics_ao_quality: the GTAO replacement's quality (effect_gtao); read at start.</summary>
        public static readonly Choice[] AoQualities =
        {
            new(L.T("Regular GTAO"), "0"),
            new(L.T("High (full-res bitmask GTAO, denoised, experimental)"), "1"),
        };

        /// <summary>graphics_point_fog_falloff: the lamp fog's shader.</summary>
        public static readonly Choice[] PointFogFalloff =
        {
            new(L.T("Classic"), "0"),
            new(L.T("Inverse-square"), "1"),
        };

        public static readonly Choice[] CameraTuning =
        {
            new(L.T("Original (the game's camera)"), "original", L.T("As the game has it, at any frame rate")),
            new(L.T("FPS++ retune"), "fps++", L.T("Kyo's 60 FPS++ camera: further back and slower to follow")),
        };

        // No Lowest (2: models without a third level, some floors among them, were not drawn): the
        // game reads a saved 2 as 1, and so does this list. Highest (-2) is an opt-in: its patch
        // reaches one of the game's three model draw paths, so objects past their nearest detail
        // level can pop in. A -2 saved before settings_rev 2 was turned into 0 (IniFile.MigrateRev).
        public static readonly Choice[] ModelLod =
        {
            new(L.T("Highest (-2, objects can pop in)"), "-2",
                L.T("Sharper models up close, but objects past about 10-15 m can pop in or vanish")),
            new(L.T("As in the game"), "0"),
            new(L.T("Lower (1)"), "1"),
        };

        // Shadow map sizes (engine/graphics.cpp, Lantern 4889a8a8b): 0 the game's, 1 high, 2 highest; after a restart.
        public static readonly Choice[] SunShadows =
        {
            new(L.T("As in the game"), "0"),
            new(L.T("High (4096)"), "1"),
            new(L.T("Highest (8192)"), "2"),
        };
        public static readonly Choice[] LampShadows =
        {
            new(L.T("As in the game"), "0"),
            new(L.T("High (x2)"), "1"),
            new(L.T("Highest (x4)"), "2"),
        };

        public static readonly Choice[] MotionBlurQuality =
        {
            new(L.T("As in the game"), "0"),
            new(L.T("High"), "1"),
        };

        public static string ModelLodShown(string value) => value switch { "2" => "1", "-2" or "0" or "1" => value, _ => "0" };

        public static readonly Choice[] FpsModes =
        {
            new("60 FPS", "60"),
            new("90 FPS", "90", L.T("Includes the sprint fix for high frame rates")),
            new("120 FPS", "120", L.T("For 120 Hz screens")),
            new("144 FPS", "144", L.T("For 144 Hz screens")),
            new(L.T("Uncapped"), "uncap", L.T("No frame-rate limit: the game's timing follows its frame rate. It can freeze at the end of a boss intro (Vicar Amelia's)")),
            new(L.T("Custom"), Custom, L.T("Any frame limit from 30 to 1000 FPS: set it below. The timing is the uncapped one, held at your limit")),
            new(L.T("30 FPS (as on PS4)"), "30"),
        };

        /// <summary>The DLSS model (BB_DLSS_PRESET): NVIDIA's render presets.</summary>
        public static readonly Choice[] DlssModels =
        {
            new(L.T("Automatic (per quality)"), "auto", L.T("NVIDIA's DLSS 4.5 pairing: K for DLAA, Quality and Balanced, M for Performance, L for Ultra Performance")),
            new(L.T("Transformer (preset K)"), "k", L.T("The newer model: steadier thin and moving objects (a weapon on the back, railings)")),
            new(L.T("Transformer 2 (preset M)"), "m", L.T("DLSS 4.5's model for Performance: sharper, a little heavier")),
            new(L.T("Transformer 2 (preset L)"), "l", L.T("DLSS 4.5's model for Ultra Performance")),
            new(L.T("Transformer (preset J)"), "j", L.T("Like K, slightly less ghosting and a little more flicker")),
            new(L.T("The DLL's default"), "default", L.T("Whatever the included DLSS version picks for each quality mode")),
        };

        /// <summary>The key that opens the port's in-game menu (bbport.ini menu_key, an SDL key name; Insert always works
        /// too). Keys the game, the menu or the engine use are left out (engine: input/menu_key.h).</summary>
        public static readonly Choice[] MenuKeys =
        {
            new("Insert", "Insert"), new("Home", "Home"), new("End", "End"), new("Page Up", "PageUp"),
            new("Page Down", "PageDown"), new("Pause", "Pause"), new("Scroll Lock", "ScrollLock"),
            new("F1", "F1"), new("F3", "F3"), new("F4", "F4"), new("F5", "F5"), new("F6", "F6"), new("F7", "F7"),
            new("F8", "F8"), new("F9", "F9"), new("F10", "F10"), new("F12", "F12"),
        };

        /// <summary>What opens the port's in-game settings menu (BB_OVERLAY_KEYS).</summary>
        public static readonly Choice[] OverlayKeys =
        {
            new(L.T("Menu key or L3 + R3"), "both", L.T("The menu key (Insert unless you pick another), or both sticks pressed on a controller")),
            new(L.T("Menu key only"), "insert", L.T("Pressing both sticks in a fight no longer opens it")),
            new(L.T("Off"), "off", L.T("The menu never opens; settings stay in the launcher and the game's PC menus")),
        };

        /// <summary>The language of the port's in-game settings menu (Insert / L3+R3; bbport.ini menu_language) for a
        /// launcher language (ui_language): the same one where the menu has it (engine bbport_settings.cpp
        /// MenuLanguageCodes), else English. There is no separate choice for it.</summary>
        public static string MenuLanguage(string uiLanguage) => uiLanguage switch
        {
            "pt-BR" => "pt_BR",
            "zh-CN" => "zh_CN",
            "de" or "es" or "fr" or "it" or "pl" or "tr" or "ru" => uiLanguage,
            _ => "en",
        };

        public static readonly Choice[] PresentModes =
        {
            new(L.T("Mailbox"), "Mailbox", L.T("Low latency without tearing")),
            new(L.T("FIFO (VSync)"), "Fifo", L.T("Classic vertical sync")),
            new(L.T("FIFO Relaxed"), "FifoRelaxed", L.T("VSync that tears instead of stuttering when a frame is late")),
            new(L.T("Immediate"), "Immediate", L.T("Lowest latency; may tear")),
        };

        public static readonly Choice[] DrawPipe =
        {
            new(L.T("Automatic"), "", L.T("On with 8 or more CPU threads")),
            new(L.T("On"), "1"),
            new(L.T("Off"), "0", L.T("More stable, but slower")),
        };

        // Legacy CPU (bb-start, BB_LEGACY_CPU): automatic turns it on when the CPU lacks BMI1, LZCNT or MOVBE.
        public static readonly Choice[] LegacyCpu =
        {
            new(L.T("Automatic"), "", L.T("On when this CPU needs it")),
            new(L.T("On"), "1", L.T("Also on a newer CPU (for testing)")),
            new(L.T("Off"), "0"),
        };

        public static readonly Choice[] GameLanguages =
        {
            new("English", "1"),
            new(L.T("Russian"), "8"),
            new(L.T("Japanese"), "0"),
            new(L.T("French"), "2"),
            new(L.T("Spanish"), "3"),
            new(L.T("German"), "4"),
            new(L.T("Italian"), "5"),
            new(L.T("Portuguese (Brazil)"), "17"),
        };

        public static readonly Choice[] HdrPaperWhite =
        {
            new(L.T("100 nits"), "100"), new(L.T("150 nits"), "150"), new(L.T("200 nits (default)"), "200"),
            new(L.T("250 nits"), "250"), new(L.T("300 nits"), "300"), new(L.T("400 nits"), "400"),
        };

        public static readonly Choice[] HdrPeak =
        {
            new(L.T("400 nits"), "400"), new(L.T("600 nits"), "600"), new(L.T("800 nits"), "800"), new(L.T("1000 nits (default)"), "1000"),
            new(L.T("1500 nits"), "1500"), new(L.T("2000 nits"), "2000"), new(L.T("4000 nits"), "4000"),
        };

        /// <summary>button_prompts: the game's button icons as keys while the keyboard or mouse is in use, always, or never.</summary>
        public static readonly Choice[] ButtonPrompts =
        {
            new(L.T("Automatic (default)"), "auto"), new(L.T("Keyboard"), "keyboard"), new(L.T("Controller"), "controller"),
        };

        /// <summary>pad_icons: the game's controller icons as they are (PlayStation's) or as an Xbox controller's buttons; automatic follows the controller in use.</summary>
        public static readonly Choice[] PadIcons =
        {
            new(L.T("Automatic (default)"), "auto"), new("PlayStation", "playstation"), new("Xbox", "xbox"),
        };

        public static readonly Choice[] HdrMode =
        {
            new(L.T("Native (default)"), "native"), new(L.T("Expanded"), "expand"),
            new("Native+ (restart)", "nativeplus",
                "Native+ HDR by LRF17 (github.com/LRF17/LanternEngine-NativePlusHDR). Tone mappers: Vanilla+ by souperman9 (from his RenoDX Bloodborne mod); PsychoV built on PsychoV-30 and the hue correction from RenoDX (© 2026 Carlos Lopez, MIT License, github.com/clshortfuse/renodx)."),
        };

        /// <summary>hdr_tonemapper with Native+ (hdr_mode=nativeplus): 5 Vanilla+ (souperman9's, from his RenoDX Bloodborne mod; the default) or 4 PsychoV (RenoDX's PsychoV-30 with Vanilla+'s bloom; its Vanilla+ Highlights and Hue Correction are in the in-game menu). 7, Native+ 0.9.38.2's PsychoV, shows as PsychoV (HdrToneMapperValue): the engine reads it as PsychoV with both sliders at 100 %.</summary>
        public static readonly Choice[] HdrToneMapper =
        {
            // The segmented buttons show the label up to " (".
            new("Vanilla+ (by souperman9, default)", "5"), new("PsychoV (PsychoV-30, sliders in game)", "4"),
        };

        /// <summary>The stored hdr_tonemapper as a HdrToneMapper choice, as the engine reads it: 4 and 7 PsychoV, anything else Vanilla+. A stored 7 is shown as PsychoV but left as it is until changed, so the engine still reads its sliders at 100 %.</summary>
        public static string HdrToneMapperValue(string stored) => stored == "4" || stored == "7" ? "4" : "5";


        public static readonly Choice[] HdrBoost =
        {
            new(L.T("Off"), "0"), new(L.T("Low (default)"), "0.25"), new(L.T("Medium"), "0.5"), new(L.T("High"), "1"),
        };

        public static readonly Choice[] HdrUiBrightness =
        {
            new(L.T("Dimmer"), "0.75"), new(L.T("Paper white (default)"), "1"), new(L.T("Brighter"), "1.25"), new(L.T("Much brighter"), "1.5"),
        };

        public static readonly Choice[] HdrUiColor =
        {
            new(L.T("Exact (sRGB)"), "0"), new(L.T("In between"), "0.5"), new(L.T("Vivid (default)"), "1"),
        };

        public static readonly Choice[] SignTimeout =
        {
            new(L.T("30 seconds (default)"), "30"), new(L.T("60 seconds"), "60"), new(L.T("The game's own (180 seconds)"), "0"),
        };

        public static readonly Choice[] LiveResolution =
        {
            new(L.T("Automatic (by GPU)"), "auto"),
            new(L.T("Off (faster)"), "0"),
            new(L.T("On"), "1"),
        };

        public static readonly Choice[] Readbacks =
        {
            new(L.T("Relaxed"), "", L.T("Default")),
            new(L.T("Off"), "0"),
            new(L.T("Precise"), "2"),
        };

        public static readonly Choice[] SoundOutput =
        {
            new("WASAPI", "", L.T("Default")),
            new("DirectSound", "directsound"),
            new(L.T("DirectSound, larger buffer"), "directsound_large"),
        };

        public static readonly Choice[] LaunchMethods =
        {
            new("Nightwatch Co-op", "windows", L.T("Prepares mods and patches, then starts the engine (out\\bb-probe.exe)")),
            new(L.T("Custom command"), "custom", L.T("Runs a program of your choice with the settings as environment variables")),
        };

        public static int IndexOf(IReadOnlyList<Choice> choices, string value)
        {
            for (var i = 0; i < choices.Count; i++)
                if (choices[i].Value == value)
                    return i;
            // A number written another way (the engine saves "1.00" for "1"): the same choice.
            if (double.TryParse(value, System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out var number))
                for (var i = 0; i < choices.Count; i++)
                    if (double.TryParse(choices[i].Value, System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out var option) &&
                        Math.Abs(option - number) < 1e-6)
                        return i;
            return 0;
        }
    }
}
