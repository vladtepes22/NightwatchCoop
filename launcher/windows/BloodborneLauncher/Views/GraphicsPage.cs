using System.IO;
using System.Windows.Controls;
using BloodborneLauncher.Core;
using Wpf.Ui.Controls;
using TextBlock = System.Windows.Controls.TextBlock;

namespace BloodborneLauncher.Views
{
    /// <summary>Upscaling, the game's graphics patches (applied at start), picture, camera and lighting.</summary>
    public sealed class GraphicsPage : LauncherPage
    {
        public override bool ShowsIni => true;

        private readonly TextBlock _upscalerHint, _dlssHint;
        private TextBlock? _motionBlurHint;
        private readonly SettingRow _glowSizeCard;
        private readonly SettingRow _presetCard, _renderScaleCard;
        private readonly AdvancedSection _upscalerMore;
        private readonly List<SettingRow> _dlssRows = new();

        public GraphicsPage() : base(L.T("Graphics"),
            L.T("Stored in bbport.ini; the upscaler can also be changed in game (the menu key or L3 + R3)."))
        {
            // Presets (Views/PresetsWindow.cs) fill in the settings below (picture, effects, lighting); they stay editable.
            Add(Card(SymbolRegular.Gauge24, L.T("Best settings for this PC"), Hardware.Detect().Summary,
                Row(SmallButton(L.T("Recommend…"), SymbolRegular.Sparkle24, (_, _) => MainWindow.Instance!.OfferBestSettings(firstRun: false)),
                    SmallButton(L.T("Presets…"), SymbolRegular.Options24, (_, _) => PresetsWindow.Open())), out _));

            Group(L.T("Upscaler"));
            var fsr411 = Fsr4VkFound() && !Amd();
            var saved = Ini.Get("upscaler");
            if (Choices.MigrateUpscaler(saved, fsr411) is { } migrated && migrated != saved) Ini.Set("upscaler", migrated);
            IniCombo(SymbolRegular.Sparkle24, L.T("Method"), null,
                fsr411 ? Choices.Upscalers : Choices.Upscalers.Where(c => c.Value != "fsr411").ToArray(), "upscaler", changed: UpdateUpscaler);
            _upscalerHint = (TextBlock)((SettingRow)Body.Children[^1]).Tag;

            IniCombo(SymbolRegular.ZoomIn24, L.T("Quality preset"), L.T("How far below the output resolution the game renders"),
                Choices.Presets, "preset", changed: UpdateUpscaler);
            _presetCard = (SettingRow)Body.Children[^1];
            // The Custom preset's ratio (render_scale), the engine's PresetScale: 1.0 renders at the
            // output (DLAA with DLSS), 3.0 is Ultra Performance.
            SliderRow(SymbolRegular.SlideSize24, L.T("Render scale (Custom preset)"),
                L.T("Output size divided by this is the render size: 1.00 renders at the output, 1.30 a little below, 3.00 like Ultra Performance. FSR 4 and DLSS use the nearest preset's model"),
                1.0, 3.0, 0.05, () => ParseDouble(Ini.Get("render_scale", "1.30"), 1.3), v => Ini.Set("render_scale", Fmt(v)), format: "x0.00", valueWidth: 56);
            _renderScaleCard = (SettingRow)Body.Children[^1];

            // Method alone, the quality preset once one is chosen; the rest folded under Advanced
            // (UpdateUpscaler shows only the rows that apply to the method).
            var more = Advanced();
            _upscalerMore = (AdvancedSection)more.Parent;
            IniToggle(SymbolRegular.Eyedropper24, L.T("Sharpening (RCAS)"), L.T("Works with every option above, TAA included: turn it up if the picture looks soft"), "sharpen", more);
            SliderRow(SymbolRegular.SlideSize24, L.T("Sharpening strength"), L.T("Up to 1: the upscaler's own sharpening. Above 1: an extra pass"), 0, 2, 0.05,
                () => ParseDouble(Ini.Get("sharpness"), 0.5), v => Ini.Set("sharpness", Fmt(v)), into: more);
            SliderRow(SymbolRegular.Image24, L.T("Texture mip bias"),
                L.T("Added to the texture detail the upscaler asks for: below 0 sharper textures (more shimmer), above 0 softer. 0 is the upscaler's own"),
                -2, 1, 0.05, () => ParseDouble(Ini.Get("mip_bias", "0"), 0), v => Ini.Set("mip_bias", Fmt(v)), format: "+0.00;-0.00;0.00", into: more, valueWidth: 56);
            IniToggle(SymbolRegular.ArrowMove24, L.T("Object motion vectors"), L.T("Less ghosting on characters; costs about 10% FPS"), "object_motion", more);
            IniCombo(SymbolRegular.BrainCircuit24, L.T("DLSS model"),
                L.T("Which NVIDIA model DLSS runs. Also in game (the menu key or L3 + R3), where it changes at once"), Choices.DlssModels, "dlss_preset", more);
            _dlssRows.Add((SettingRow)more.Children[^1]);
            ToggleRow(SymbolRegular.BrightnessHigh24, L.T("DLSS auto exposure"),
                L.T("DLSS works out each frame's exposure itself, for the game's finished frame too. Can calm ghosting in dark scenes"),
                () => Ini.Get("dlss_auto_exposure", "0") == "1", v => Ini.Set("dlss_auto_exposure", v ? "1" : "0"), more);
            _dlssRows.Add((SettingRow)more.Children[^1]);
            ToggleRow(SymbolRegular.Image24, L.T("DLSS sharper textures"),
                L.T("One more mip level of texture detail under DLSS, as NVIDIA's guide asks. Off: the render-to-output ratio only"),
                () => Ini.Get("dlss_mip_bias", "1") != "0", v => Ini.Set("dlss_mip_bias", v ? "1" : "0"), more);
            _dlssRows.Add((SettingRow)more.Children[^1]);
            Add(Card(SymbolRegular.DeveloperBoard24, "DLSS", "", null, out _dlssHint), more);
            _dlssRows.Add((SettingRow)more.Children[^1]);

            // Our patches to the game's graphics, applied when it starts (the gameplay ones are on Mods & Patches).
            Group(L.T("Game graphics"));
            ComboRow(SymbolRegular.Cube24, L.T("Model detail"), null, Choices.ModelLod,
                () => Choices.ModelLodShown(Ini.Get("model_lod")), v => Ini.Set("model_lod", v));
            IniCombo(SymbolRegular.WeatherSunny24, L.T("Sun shadow resolution"), L.T("Higher needs more video memory"),
                Choices.SunShadows, "graphics_shadow_resolution");
            IniCombo(SymbolRegular.Lightbulb24, L.T("Lamp shadow resolution"), L.T("Higher needs more video memory"),
                Choices.LampShadows, "graphics_local_shadow_resolution");
            IniCombo(SymbolRegular.Blur24, L.T("Motion blur quality"), L.T("Smoother motion blur; motion blur must be on"),
                Choices.MotionBlurQuality, "graphics_motion_blur_quality");
            foreach (var effect in Choices.Effects.Take(Choices.FirstLightingEffect).Where(e => !Choices.GameplayEffect(e.Key)))
            {
                var motionBlur = effect.Key == "effect_motion_blur";
                IniToggle(SymbolRegular.Color24, effect.Title, effect.Hint, effect.Key, changed: motionBlur ? UpdateUpscaler : null, on: effect.Default);
                if (motionBlur) _motionBlurHint = ((SettingRow)Body.Children[^1]).Hint;
            }

            // Kyo's Performance Patch v3: scene colour targets as R11G11B10F. Render only, so co-op partners may differ.
            IniToggle(SymbolRegular.Flash24, L.T("Lighter scene colour format"),
                L.T("About 2% more FPS; very slight banding is possible in dark fog. No effect on co-op partners. Applies after a restart"),
                "effect_scene_r11g11b10f");

            // The engine's picture and camera controls (bbport_settings.cpp clamps the same ranges).
            Group(L.T("Picture"));
            var picture = new StackPanel();
            IniToggle(SymbolRegular.Color24, L.T("Picture tuning"), L.T("Turns the settings below on, live. Also in the game's System menu (PC Graphics, PC Effects, PC Colour) and the in-game menu"), "graphics_controls");
            IniToggle(SymbolRegular.CircleHalfFill24, L.T("Vignette"), null, "graphics_vignette", picture, on: true); // engine default on
            Body.Children.Add(picture);
            // The sliders, folded until opened.
            var adjustments = Advanced(L.T("Picture adjustments"));
            IniSlider(SymbolRegular.DarkTheme24, L.T("Ambient occlusion strength"), 0, 3, "graphics_ao_strength", adjustments);
            IniSlider(SymbolRegular.WeatherSunny24, L.T("Shadow distance"), 0.5, 4, "graphics_shadow_scale", adjustments);
            IniSlider(SymbolRegular.Lightbulb24, L.T("Bloom"), 0, 3, "graphics_bloom", adjustments);
            IniSlider(SymbolRegular.Color24, L.T("Saturation"), 0, 3, "graphics_saturation", adjustments);
            IniSlider(SymbolRegular.BrightnessHigh24, L.T("Brightness"), 0, 3, "graphics_brightness", adjustments);
            IniSlider(SymbolRegular.DarkTheme24, L.T("Contrast"), 0.8, 1.2, "graphics_contrast", adjustments, step: 0.01);
            IniSlider(SymbolRegular.Color24, L.T("Hue"), -180, 180, "graphics_hue", adjustments, step: 1, fallback: 0);
            IniSlider(SymbolRegular.WeatherFog24, L.T("Fog"), 0, 3, "graphics_fog", adjustments);

            Group(L.T("Camera"));
            IniToggle(SymbolRegular.Camera24, L.T("Camera tuning"), L.T("Turns the three settings below on"), "camera_controls");
            IniSlider(SymbolRegular.ZoomOut24, L.T("Field of view"), 1, 1.5, "camera_fov_scale");
            IniSlider(SymbolRegular.ArrowMaximize24, L.T("Distance"), 0.5, 1.5, "camera_distance_scale");
            IniSlider(SymbolRegular.ArrowBidirectionalUpDown24, L.T("Height"), 0.5, 1.5, "camera_height_scale");

            // Optional lighting: all off, needs an upscaler on (bbport_settings.h EffectFirstLighting).
            Group(L.T("Lighting"));
            Body.Children.Add(Text(L.T("Optional lighting passes; all off by default. They need an upscaler on"), "Faint"));
            foreach (var effect in Choices.Effects.Skip(Choices.FirstLightingEffect))
            {
                IniToggle(SymbolRegular.Lightbulb24, effect.Title, effect.Hint, effect.Key, on: effect.Default);
                if (effect.Key == "effect_gtao")
                    IniCombo(SymbolRegular.Lightbulb24, L.T("Ambient occlusion quality"),
                        Choices.Hint(L.T("High looks sharper and steadier but costs more GPU time"),
                            L.T("Needs Better ambient occlusion (GTAO) on"), L.T("Applies after a restart")),
                        Choices.AoQualities, "graphics_ao_quality");
                if (effect.Key == "effect_gtao")
                    IniToggle(SymbolRegular.Lightbulb24, L.T("Smooth normals for AO and indirect light"), Choices.SmoothNormalsHint,
                        "graphics_smooth_normals");
            }
            IniSlider(SymbolRegular.Lightbulb24, L.T("Indirect lighting strength"), 0, 12, "graphics_gi_strength", fallback: 6);
            IniSlider(SymbolRegular.Lightbulb24, L.T("Reflection strength"), 0, 3, "graphics_ssr_intensity");
            IniSlider(SymbolRegular.Lightbulb24, L.T("Volumetric sunlight strength"), 0, 3, "graphics_volumetric_intensity", fallback: 0.2);
            IniSlider(SymbolRegular.Lightbulb24, L.T("Lamp fog strength"), 0, 3, "graphics_point_fog_intensity", fallback: 0.2);
            ComboRow(SymbolRegular.Lightbulb24, L.T("Lamp fog falloff"),
                L.T("Classic is the original lamp fog. Inverse-square gives a bright, tight glow at each flame that falls off fast, and costs more GPU time than classic. Needs Fog around lamps."),
                Choices.PointFogFalloff, () => Ini.Get("graphics_point_fog_falloff", "0"), v => Ini.Set("graphics_point_fog_falloff", v),
                changed: UpdateGlowSize);
            SliderRow(SymbolRegular.Lightbulb24, L.T("Lamp fog glow size"), L.T("Used by the inverse-square falloff"), 0.03, 0.2, 0.01,
                () => ParseDouble(Ini.Get("graphics_point_fog_glow_size", Fmt(0.08)), 0.08), v => Ini.Set("graphics_point_fog_glow_size", Fmt(v)));
            _glowSizeCard = (SettingRow)Body.Children[^1];
            UpdateGlowSize();

            Ws.PortChanged += UpdateUpscaler;
            OnRetire(() => Ws.PortChanged -= UpdateUpscaler);
        }

        private void IniSlider(SymbolRegular icon, string title, double min, double max, string key, Panel? into = null,
            double step = 0.05, double fallback = 1.0) =>
            SliderRow(icon, title, null, min, max, step, () => ParseDouble(Ini.Get(key, Fmt(fallback)), fallback), v => Ini.Set(key, Fmt(v)), into: into);

        private void UpdateGlowSize() => _glowSizeCard.IsEnabled = Ini.Get("graphics_point_fog_falloff", "0") == "1";

        public override void OnShown() { UpdateUpscaler(); UpdateGlowSize(); }

        private static bool DlssFound() =>
            Paths.DlssRuntime != null; // the engine has DLSS built in; NVIDIA's runtime sits beside it

        private void UpdateUpscaler()
        {
            var value = Ini.Get("upscaler");
            string? hint = value switch
            {
                "fsr" when !FsrSdkFound() =>
                    L.T("fsr_sdk is missing from the engine folder: the game falls back to FSR 3.1"),
                "fsr" when Amd() =>
                    L.T("AMD FSR SDK 2.4: FSR 4.1.2 on Radeon RX 6000 and newer and on supported Ryzen APUs, FSR 3.1.6 on older Radeons. The SDK picks the model"),
                "fsr" =>
                    L.T("AMD FSR SDK 2.4: FSR 3.1.6 on this GPU (AMD's FSR 4 runs on Radeon only). FSR 4.1.1 (fsr4vk, experimental) is the other choice here"),
                "fsr3" =>
                    L.T("The older FSR (3.1.6), built into the engine: works on every GPU and is lighter than FSR 4 on Radeon RX 6000 and 7000"),
                "fsr411" =>
                    L.T("Through fsr4vk (included, experimental): FSR 4.1.1 on NVIDIA and Intel GPUs with the needed Vulkan features. Choose FSR if it looks wrong"),
                "dlss" => DlssFound()
                    ? L.T("Needs an NVIDIA GeForce RTX GPU; others fall back to FSR 3.1") +
                      (Ini.Get("preset", "0") == "0" ? L.T(". With Native AA this is DLAA: DLSS as anti-aliasing at full resolution") : "")
                    : L.T("DLSS files are missing: the game falls back to FSR 3.1"),
                "taa" => L.T("Anti-aliasing at the output resolution, without an FSR model. Softer than DLAA or FSR Native AA: add sharpening below"),
                _ => null,
            };
            SetHint(_upscalerHint, hint);
            static System.Windows.Visibility Shown(bool on) => on ? System.Windows.Visibility.Visible : System.Windows.Visibility.Collapsed;
            var scaled = value is not ("taa" or "off");
            _presetCard.Visibility = Shown(scaled);
            _renderScaleCard.Visibility = Shown(scaled && Ini.Get("preset", "0") == "5");
            _upscalerMore.Visibility = Shown(value != "off");
            foreach (var row in _dlssRows) row.Visibility = Shown(value == "dlss");
            _upscalerMore.ShowCount();


            // An upscaler takes the finished frame at outputs other than 1920x1080 and can smear the
            // game's motion blur; More > Engine can leave the blur out there (BB_UPSCALER_NO_BLUR).
            var (w, h) = Choices.OutputSize(Ini.Get("output_res", "1920x1080"));
            if (_motionBlurHint != null)
                SetHint(_motionBlurHint, value != "off" && (w, h) != (1920, 1080) && Ini.Flag("effect_motion_blur")
                    ? L.T("With an upscaler at an output other than 1920x1080 the blur can smear. More > Engine > No motion blur smear with upscalers leaves it out there")
                    : null);

            var ngx = Paths.DlssRuntime;
            SetHint(_dlssHint, ngx != null
                ? L.F($"NVIDIA DLSS {Paths.DlssVersion(ngx)} is included ({Path.Combine("out", Path.GetFileName(ngx))})")
                : L.F($"{Path.Combine("out", "nvngx_dlss.dll")} is missing from the engine folder"));
        }

        /// <summary>The fsr4vk provider the package ships (FSR 4.1.1 on any GPU, vk_fsr4vk.cpp).</summary>
        private static bool Fsr4VkFound() =>
            File.Exists(Path.Combine(Paths.EngineDir, "fsr4vk", "amd_fidelityfx_upscaler_vk.dll"));

        private static bool FsrSdkFound() => FsrSdkHas("amd_fidelityfx_upscaler_vk.dll");

        /// <summary>The AMD FSR SDK's loader and one of its effects in the engine's fsr_sdk folder.</summary>
        internal static bool FsrSdkHas(string effect) =>
            File.Exists(Path.Combine(Paths.EngineDir, "fsr_sdk", "amd_fidelityfx_loader_vk.dll")) &&
            File.Exists(Path.Combine(Paths.EngineDir, "fsr_sdk", effect));

        private static bool Amd() => Hardware.Detect().Vendor == "AMD";
    }
}
