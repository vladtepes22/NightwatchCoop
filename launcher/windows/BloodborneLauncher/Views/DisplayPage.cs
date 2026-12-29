using BloodborneLauncher.Core;
using Wpf.Ui.Controls;
using System.Windows;
using System.Windows.Controls;

namespace BloodborneLauncher.Views
{
    /// <summary>Screen and frame rate, frame generation, FPS counter, HDR and the language of the port's in-game menu.</summary>
    public sealed class DisplayPage : LauncherPage
    {
        public override bool ShowsIni => true;

        private readonly ComboBox _monitor = new() { Width = 360, VerticalAlignment = VerticalAlignment.Center };
        private bool _refreshingMonitors;
        // Native+'s tone mapper row and the Highlight boost Native+ does not use.
        private FrameworkElement? _hdrBoostRow, _hdrToneMapperRow;
        private readonly System.Windows.Controls.TextBlock _frameGenHint;
        private readonly SettingRow _frameGenFramesCard, _frameGenDynamicCard, _reflexCard, _frameGenCapCard;

        public override void OnShown()
        {
            RefreshMonitors();
            RefreshNativePlusRows();
            UpdateFrameGen();
        }

        /// <summary>Frame generation: only the rows that apply to the chosen kind (DLSS's own with DLSS, even pacing
        /// with either, nothing when it is off), and what stands in its way. The upscaler is chosen on the Graphics
        /// page, so this runs again whenever the page is shown.</summary>
        private void UpdateFrameGen()
        {
            static Visibility Shown(bool on) => on ? Visibility.Visible : Visibility.Collapsed;
            var frameGen = Ini.Get("frame_gen", "off");
            _frameGenFramesCard.Visibility = Shown(frameGen == "dlss");
            _frameGenDynamicCard.Visibility = Shown(frameGen == "dlss");
            _reflexCard.Visibility = Shown(frameGen == "dlss");
            _frameGenCapCard.Visibility = Shown(frameGen != "off");
            SetHint(_frameGenHint, frameGen switch
            {
                "dlss" when !StreamlineFound() => L.T("NVIDIA Streamline (sl.interposer.dll, sl.dlss_g.dll) is missing from the engine folder: the game uses no frame generation"),
                "dlss" when !DlssFrameGenGpu() => L.T("Needs an NVIDIA RTX 40 or 50 GPU with Hardware-accelerated GPU scheduling on; other GPUs: choose FSR"),
                "dlss" => L.T("RTX 40: 2x; RTX 50: up to 6x. Loaded when the game starts; in game you can switch it off and on (the menu key or L3 + R3)"),
                "fsr3" when Hardware.Detect() is { Rdna4: true } && !FsrFrameGenFound() => L.T("amd_fidelityfx_framegeneration_vk.dll is missing from the engine's fsr_sdk folder: the game uses the built-in FSR 3.1 frame generation"),
                "fsr3" when Hardware.Detect() is { Vendor: "AMD" } => L.T("Radeon RX 9000 on Windows 11: FSR 4 (ML) frame generation; older Radeons: FSR 3.1. Applies when the game starts (while it runs, after a restart); not in menus, movies, loading screens or with HDR output"),
                "fsr3" => L.T("Any GPU. Not in menus, movies or with HDR output"),
                "fsr" when !FsrFrameGenFound() => L.T("amd_fidelityfx_framegeneration_vk.dll is missing from the engine's fsr_sdk folder: the game uses the built-in FSR 3.1 frame generation"),
                "fsr" when Hardware.Detect() is { Vendor: "AMD" } => L.T("Radeon RX 9000 on Windows 11: FSR 4 (ML) frame generation; older Radeons: FSR 3.1. Applies when the game starts (while it runs, after a restart); not in menus, movies, loading screens or with HDR output"),
                "fsr" => L.T("FSR 3.1 frame generation from the AMD FSR SDK on this GPU (FSR 4 frame generation needs a Radeon RX 9000). Applies when the game starts (while it runs, after a restart); not in menus, movies, loading screens or with HDR output"),
                _ => null,
            });
            if (frameGen != "off" && Ini.Get("upscaler") == "off")
                SetHint(_frameGenHint, L.T("Frame generation needs an upscaler (or TAA): choose one on the Graphics page"));
            // NW-666485f: with frame generation the game itself runs near half the shown rate, under what the 90-144
            // patches' timing expects, and lifts drop riders. 60 (or Uncapped with even pacing) keeps them in step.
            else if (frameGen != "off" && S.Str("fps_mode") is "90" or "120" or "144")
                SetHint(_frameGenHint, L.T("With frame generation the game itself runs at about half the frame rate shown, slower than the 90 to 144 FPS patches expect, and lifts can drop you. Choose 60 FPS (or Uncapped with even pacing) for frame generation"));
        }

        /// <summary>An RTX 40 or 50 card (desktop or laptop): the GPUs NVIDIA's frame generation runs on.</summary>
        private static bool DlssFrameGenGpu() =>
            Hardware.Detect() is { Rtx: true } hardware &&
            System.Text.RegularExpressions.Regex.IsMatch(hardware.Gpu, @"RTX\s*(PRO\s*)?[45]0\d\d", System.Text.RegularExpressions.RegexOptions.IgnoreCase);

        /// <summary>AMD FSR Frame Generation's DLLs in the engine's fsr_sdk folder (engine/tools/fetch_fsr_sdk.sh).</summary>
        private static bool FsrFrameGenFound() => GraphicsPage.FsrSdkHas("amd_fidelityfx_framegeneration_vk.dll");

        /// <summary>NVIDIA Streamline's runtime beside the engine (tools/fetch_streamline.sh): DLSS Frame Generation.</summary>
        private static bool StreamlineFound() =>
            System.IO.File.Exists(System.IO.Path.Combine(Paths.BinariesDir, "sl.interposer.dll")) &&
            System.IO.File.Exists(System.IO.Path.Combine(Paths.BinariesDir, "sl.dlss_g.dll"));

        /// <summary>hdr_mode, Native+'s name before Native+ 0.9.38.2 (psychov30) read as nativeplus.</summary>
        private string HdrMode()
        {
            var mode = Ini.Get("hdr_mode", "native");
            return mode == "psychov30" ? "nativeplus" : mode;
        }

        private void RefreshNativePlusRows()
        {
            var nativePlus = HdrMode() == "nativeplus";
            if (_hdrBoostRow != null) _hdrBoostRow.Visibility = nativePlus ? Visibility.Collapsed : Visibility.Visible;
            if (_hdrToneMapperRow != null) _hdrToneMapperRow.Visibility = nativePlus ? Visibility.Visible : Visibility.Collapsed;
        }

        private void RefreshMonitors()
        {
            _refreshingMonitors = true;
            try
            {
                var saved = S.Str("display_device");
                _monitor.Items.Clear();
                _monitor.Items.Add(new ComboBoxItem { Content = L.T("Default (Windows primary monitor)"), Tag = "" });
                foreach (var monitor in WindowsMonitors.All())
                    _monitor.Items.Add(new ComboBoxItem { Content = monitor.Label, Tag = monitor.Device,
                        ToolTip = $"{monitor.Width} × {monitor.Height}; {monitor.Device}" });
                var selected = _monitor.Items.Cast<ComboBoxItem>().FirstOrDefault(i => string.Equals(i.Tag as string, saved, StringComparison.OrdinalIgnoreCase));
                if (selected == null && saved.Length > 0)
                {
                    selected = new ComboBoxItem { Content = L.F($"Disconnected monitor ({saved})"), Tag = saved };
                    _monitor.Items.Add(selected);
                }
                _monitor.SelectedItem = selected ?? _monitor.Items[0];
            }
            finally { _refreshingMonitors = false; }
        }

        /// <summary>Output resolution: a named size, the display's own, or Custom with its width and
        /// height (the engine takes any even WxH from 640 × 360 to 16384 × 8640).</summary>
        private void OutputResolutionRows()
        {
            static bool Named(string v) => v == "auto" || Choices.OutputResolutions.Any(c => c.Value == v && c.Value != Choices.Custom);
            var widthBox = new Wpf.Ui.Controls.TextBox { Width = 90, PlaceholderText = L.T("Width"), PlaceholderEnabled = true };
            var heightBox = new Wpf.Ui.Controls.TextBox { Width = 90, PlaceholderText = L.T("Height"), PlaceholderEnabled = true };
            var (w0, h0) = Choices.OutputSize(Ini.Get("output_res", "1920x1080"));
            widthBox.Text = w0.ToString();
            heightBox.Text = h0.ToString();
            SettingRow customRow = null!;
            System.Windows.Controls.TextBlock customNote = null!;

            void ApplyCustom()
            {
                if (!int.TryParse(widthBox.Text.Trim(), out var w) || !int.TryParse(heightBox.Text.Trim(), out var h) ||
                    !Choices.ValidCustomSize(w, h))
                {
                    SetHint(customNote, L.T("Width 640 to 16384, height 360 to 8640"));
                    return;
                }
                w &= ~1;
                h &= ~1;
                widthBox.Text = w.ToString();
                heightBox.Text = h.ToString();
                Ini.Set("output_res", $"{w}x{h}");
                SetHint(customNote, null);
                Ws.SaveSoon();
            }

            ComboRow(SymbolRegular.ResizeLarge24, L.T("Resolution"), L.T("The upscaler renders below this and fills it in"),
                Choices.OutputResolutions,
                () => { var v = Ini.Get("output_res", "1920x1080"); return Named(v) ? v : Choices.Custom; },
                v =>
                {
                    customRow.Visibility = v == Choices.Custom ? Visibility.Visible : Visibility.Collapsed;
                    if (v == Choices.Custom) ApplyCustom();
                    else Ini.Set("output_res", v);
                });

            foreach (var box in new[] { widthBox, heightBox })
            {
                box.LostFocus += (_, _) => ApplyCustom();
                box.KeyDown += (_, e) => { if (e.Key == System.Windows.Input.Key.Enter) ApplyCustom(); };
            }
            customRow = Add(Card(SymbolRegular.Ruler24, L.T("Custom resolution"),
                L.T("Your own output size, any shape (5:4, 16:10, 32:9...): the camera and UI follow it with Widescreen on"),
                Row(widthBox, new System.Windows.Controls.TextBlock { Text = "×", Margin = new Thickness(8, 0, 8, 0), VerticalAlignment = VerticalAlignment.Center }, heightBox),
                out customNote));
            customRow.Visibility = Named(Ini.Get("output_res", "1920x1080")) ? Visibility.Collapsed : Visibility.Visible;
        }

        /// <summary>Frame rate: the presets and Custom, whose own row takes a frame limit from 30 to 1000.</summary>
        private void FrameRateRows()
        {
            static string Number(int fps) => fps.ToString(System.Globalization.CultureInfo.InvariantCulture);
            var box = new Wpf.Ui.Controls.TextBox { Width = 72, PlaceholderText = Number(GameEnvironment.CustomFpsDefault), PlaceholderEnabled = true,
                Text = Number(GameEnvironment.CustomFps(S)) };
            SettingRow customRow = null!;
            System.Windows.Controls.TextBlock customNote = null!;

            void Keep(int fps)
            {
                S.Set("fps_custom", fps);
                box.Text = Number(fps);
                SetHint(customNote, null);
                Ws.SaveSoon();
                UpdateFrameGen();
            }

            void ApplyCustom()
            {
                if (GameEnvironment.ParseCustomFps(box.Text) is { } fps) Keep(fps);
                else SetHint(customNote, L.F($"A whole number from {GameEnvironment.CustomFpsMin} to {GameEnvironment.CustomFpsMax}"));
            }

            Wpf.Ui.Controls.Button Step(string text, int by)
            {
                var button = new Wpf.Ui.Controls.Button { Content = text, Width = 40, Margin = new Thickness(6, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center,
                    ToolTip = by < 0 ? L.T("1 FPS lower") : L.T("1 FPS higher") };
                button.Click += (_, _) => Keep(Math.Clamp((GameEnvironment.ParseCustomFps(box.Text) ?? GameEnvironment.CustomFps(S)) + by,
                    GameEnvironment.CustomFpsMin, GameEnvironment.CustomFpsMax));
                return button;
            }

            ComboRow(SymbolRegular.Gauge24, L.T("Frame rate"),
                L.T("Nightwatch Co-op runs the game at the rate you pick and keeps its timing right there, also when a scene runs slower. 30 FPS is the game's own"),
                Choices.FpsModes, () => S.Str("fps_mode"),
                v =>
                {
                    S.Set("fps_mode", v);
                    customRow.Visibility = v == Choices.Custom ? Visibility.Visible : Visibility.Collapsed;
                    if (v == Choices.Custom) ApplyCustom();
                }, changed: UpdateFrameGen);
            box.LostFocus += (_, _) => ApplyCustom();
            box.KeyDown += (_, e) => { if (e.Key == System.Windows.Input.Key.Enter) ApplyCustom(); };
            customRow = Add(Card(SymbolRegular.NumberSymbol24, L.T("Custom frame limit"),
                L.F($"Frames per second, {GameEnvironment.CustomFpsMin} to {GameEnvironment.CustomFpsMax}. Type a number, or use - and +"),
                Row(box, Step("-", -1), Step("+", 1)),
                out customNote));
            customRow.Visibility = S.Str("fps_mode") == Choices.Custom ? Visibility.Visible : Visibility.Collapsed;
        }

        private void IniSlider(SymbolRegular icon, string title, double min, double max, string key, Panel? into = null,
            double step = 0.05, double fallback = 1.0) =>
            SliderRow(icon, title, null, min, max, step, () => ParseDouble(Ini.Get(key, Fmt(fallback)), fallback), v => Ini.Set(key, Fmt(v)), into: into);

        public DisplayPage() : base(L.T("Display"), L.T("Resolution, window mode, FPS counter, HDR and menu language. Applied when the game starts."))
        {
            _monitor.SetResourceReference(StyleProperty, "DefaultComboBoxStyle");
            ComboSearch.Attach(_monitor);
            Group(L.T("Screen"));
            Add(Card(SymbolRegular.Desktop24, L.T("Monitor"),
                L.T("The game opens here from the start, including fullscreen and HDR. If this monitor is disconnected, the Windows primary monitor is used. Applied on the next launch."),
                _monitor, out _));
            RefreshMonitors();
            _monitor.SelectionChanged += (_, _) =>
            {
                if (_refreshingMonitors || _monitor.SelectedItem is not ComboBoxItem item) return;
                S.Set("display_device", item.Tag as string ?? "");
                Ws.SaveSoon();
            };
            OutputResolutionRows();
            SettingToggle(SymbolRegular.TextFont24, L.T("Sharp UI"),
                L.T("Menus, HUD and text drawn at the output resolution instead of 1080p stretched up: much sharper at 1440p and 4K. New: on by default in betas while it is tested. Applied on the next launch"),
                "exp_sharp_ui");
            // One choice for the window: fullscreen (bbport.ini) and borderless (launcher setting)
            // as they were, so older settings show as the mode they meant.
            ComboRow(SymbolRegular.FullScreenMaximize24, L.T("Display mode"), null, new Choice[]
                {
                    new(L.T("Windowed"), "windowed", L.T("The game in a window you can move and resize")),
                    new(L.T("Borderless"), "borderless", L.T("Fullscreen as a borderless window: trophy notifications and other windows show on top")),
                    new(L.T("Fullscreen"), "fullscreen", L.T("The driver may switch to exclusive fullscreen: lowest latency and G-SYNC's fullscreen-only mode, but windows on top are hidden")),
                },
                () => !Ini.Flag("fullscreen") ? "windowed" : S.Bool("borderless_fullscreen") ? "borderless" : "fullscreen",
                v =>
                {
                    Ini.Set("fullscreen", v == "windowed" ? "0" : "1");
                    if (v != "windowed") S.Set("borderless_fullscreen", v == "borderless");
                });
            ToggleRow(SymbolRegular.RatioOneToOne24, L.T("Widescreen"), L.T("Outputs that are not 16:9 (21:9, 32:9, 16:10, 5:4) with the right field of view and the UI kept in shape"),
                () => Ini.Get("widescreen", "1") != "0", v => Ini.Set("widescreen", v ? "1" : "0"));
            // The frame rate (from the Graphics page, 5 Dec), with frame generation right under the Screen card.
            FrameRateRows();
            IniToggle(SymbolRegular.Clock24, L.T("Live FPS clock"),
                L.T("The game steps by each frame's measured time (Mrsuss60's clock, from visy's 0.7.8) instead of the fixed frame-rate code: cloth, animation and moving platforms follow real time. On by default; not used at 30 FPS. The target can be changed in game (in-game menu, Live FPS)"), "live_fps");
            IniToggle(SymbolRegular.Clock24, L.T("Smooth menus and titles"),
                L.T("The game's menus, area titles and boss banners move at your frame rate instead of 30 steps a second. Their motion shows up to 1/30 s later. Off by default; does nothing at 30 FPS"), "smooth_menus");
            var screenMore = Advanced();
            IniCombo(SymbolRegular.ArrowSync24, L.T("Live resolution change"),
                L.T("Change the resolution in the game menu without restarting. Off is faster; turn on only if you switch resolutions in game"), Choices.LiveResolution, "live_resolution", into: screenMore);
            SettingCombo(SymbolRegular.Image24, L.T("Presentation mode"), null, Choices.PresentModes, "present_mode", into: screenMore);

            Group(L.T("Frame generation"));
            IniCombo(SymbolRegular.FastForward24, L.T("Method"),
                L.T("Extra frames between the game's own: smoother motion, a little more input lag. Needs an upscaler. Off by default"),
                Choices.FrameGeneration, "frame_gen", changed: UpdateFrameGen);
            _frameGenHint = (System.Windows.Controls.TextBlock)((SettingRow)Body.Children[^1]).Tag;
            IniCombo(SymbolRegular.Layer24, L.T("DLSS generated frames"),
                L.T("Frames shown per frame the game renders. More than 2x needs an RTX 50 GPU; the engine keeps to what the GPU allows"),
                Choices.FrameGenFrames, "frame_gen_frames");
            _frameGenFramesCard = (SettingRow)Body.Children[^1];
            IniToggle(SymbolRegular.TopSpeed24, L.T("DLSS dynamic frame generation"),
                L.T("RTX 50: the driver picks 2x, 3x or 4x moment by moment to reach your refresh rate, up to the generated frames above. Fewer generated frames when the game is fast: less lag, fewer artifacts. Also in game, with a target FPS"), "frame_gen_dynamic");
            _frameGenDynamicCard = (SettingRow)Body.Children[^1];
            IniCombo(SymbolRegular.Flash24, L.T("NVIDIA Reflex"),
                L.T("Keeps the GPU's queue short for lower input lag. Always on while DLSS Frame Generation runs"),
                Choices.Reflex, "reflex");
            _reflexCard = (SettingRow)Body.Children[^1];
            IniToggle(SymbolRegular.Timer24, L.T("Frame generation: even pacing (Uncapped)"),
                L.T("With the Uncapped frame rate: the game at the refresh rate divided by the frames shown per game frame, so every generated frame reaches the screen. The fixed rates (30 to 144) are left as they are"), "frame_gen_cap");
            _frameGenCapCard = (SettingRow)Body.Children[^1];
            UpdateFrameGen();

            // bbport: the FPS counter (was on the Graphics page among the upscaler settings).
            Group(L.T("FPS counter"));
            IniToggle(SymbolRegular.DataUsage24, L.T("Show FPS"), L.T("Also in game: the menu key or L3 + R3"), "show_fps");
            IniToggle(SymbolRegular.Wrench24, L.T("Note while shaders build"),
                L.T("\"Building shaders\" in a corner while the game builds shaders for a place it shows for the first time. Also in game: the menu key or L3 + R3"),
                "compile_note");
            // Its look and contents, folded until opened.
            var fpsLook = Advanced(L.T("FPS counter settings"));
            IniCombo(SymbolRegular.PositionToFront24, L.T("FPS counter position"), null, new Choice[]
            {
                new(L.T("Top right"), "0"), new(L.T("Top left"), "1"), new(L.T("Bottom right"), "2"), new(L.T("Bottom left"), "3"), new(L.T("Top centre"), "4"),
            }, "fps_position", fpsLook);
            IniSlider(SymbolRegular.TextFontSize24, L.T("FPS counter size"), 0.75, 2.0, "fps_scale", fpsLook);
            IniCombo(SymbolRegular.Color24, L.T("FPS counter text colour"), L.T("Any colour in game: the menu key or L3 + R3 › Other"), new Choice[]
            {
                new(L.T("White"), "#FFFFFF"), new(L.T("Yellow"), "#FFD54A"), new(L.T("Green"), "#7CFC8A"), new(L.T("Cyan"), "#6FE3FF"),
                new(L.T("Red"), "#FF5A5A"), new(L.T("Orange"), "#FFA040"), new(L.T("Pink"), "#FF8AD8"), new(L.T("Black"), "#000000"),
            }, "fps_text_color", fpsLook);
            IniSlider(SymbolRegular.Eye24, L.T("FPS counter text opacity"), 0.1, 1.0, "fps_text_opacity", fpsLook, fallback: 1.0);
            IniCombo(SymbolRegular.ColorBackground24, L.T("FPS counter background"), null, new Choice[]
            {
                new(L.T("Dark grey"), "#0F0F0F"), new(L.T("Black"), "#000000"), new(L.T("Dark red"), "#3A0A0A"), new(L.T("Dark blue"), "#0A1A3A"), new(L.T("White"), "#FFFFFF"),
            }, "fps_bg_color", fpsLook);
            IniSlider(SymbolRegular.Blur24, L.T("FPS counter background opacity"), 0.0, 1.0, "fps_bg_opacity", fpsLook, fallback: 0.5);
            IniToggle(SymbolRegular.BorderAll24, L.T("FPS counter border"), null, "fps_border", fpsLook);
            // What the counter shows (on unless turned off), folded again inside.
            var fpsParts = Advanced(L.T("What the FPS counter shows"), fpsLook);
            foreach (var (icon, key, title) in new[]
                     {
                         (SymbolRegular.TopSpeed24, "show_fps_rate", L.T("Frame rate")),
                         (SymbolRegular.Timer24, "show_fps_frame_time", L.T("Frame time")),
                         (SymbolRegular.ResizeLarge24, "show_fps_upscaler", L.T("Upscaler")),
                         (SymbolRegular.DeveloperBoard24, "show_fps_cpu", L.T("CPU usage")),
                         (SymbolRegular.Gauge24, "show_fps_gpu", L.T("GPU usage")),
                         (SymbolRegular.DataUsage24, "show_fps_vram", L.T("Video memory")),
                         (SymbolRegular.History24, "show_fps_clock", L.T("Clock")),
                     })
            {
                // CPU, GPU, video memory and clock are off unless chosen (the engine's defaults, bbport_settings.h).
                var fallback = key is "show_fps_cpu" or "show_fps_gpu" or "show_fps_vram" or "show_fps_clock" ? "0" : "1";
                ToggleRow(icon, title, L.T("Shown in the FPS counter"), () => Ini.Get(key, fallback) == "1", v => Ini.Set(key, v ? "1" : "0"), fpsParts);
                ((System.Windows.FrameworkElement)fpsParts.Children[^1]).Margin = new System.Windows.Thickness(24, 0, 0, 0);
            }

            // The menus Nightwatch adds to the game. Two switches side by side (as Allow invasions | Mods on the Play page):
            // the Nightwatch menus, and within them the new Settings screen (off = the game's System list with the PC
            // pages), greyed while the menus are off. The grid sits in a StackPanel so it goes into the group's pane.
            Group(L.T("Game UI"));
            var menusRow = new Grid();
            menusRow.ColumnDefinitions.Add(new ColumnDefinition());
            menusRow.ColumnDefinitions.Add(new ColumnDefinition());
            var menusCol = new StackPanel();
            var screenCol = new StackPanel();
            Grid.SetColumn(screenCol, 1);
            menusRow.Children.Add(menusCol);
            menusRow.Children.Add(screenCol);
            Body.Children.Add(new StackPanel { Children = { menusRow } });
            ToggleSwitch settingsScreen = null!;
            var pcMenus = IniToggle(SymbolRegular.TextBulletListSquare24, L.T("Nightwatch menus in the game"),
                L.T("The PC menus Nightwatch Co-op adds to the game: the extra pages in System (PC graphics, controls, camera), the title ") +
                L.T("screen's entries and Rebirth at the Doll. Off: only the game's own menus, as on PS4; the launcher and the ") +
                L.T("overlay (the menu key or L3 + R3) still change every setting. Takes effect at the next start"),
                "pc_menus", menusCol, () => settingsScreen.IsEnabled = Ini.Get("pc_menus", "1") != "0", on: true);
            settingsScreen = IniToggle(SymbolRegular.Settings24, L.T("New Settings screen"),
                L.T("New Settings screen: the pause menu's Settings page; off shows the game's System list with the PC pages instead. Only with the menus on."),
                "settings_screen", screenCol, on: true);
            settingsScreen.IsEnabled = pcMenus.IsChecked == true;

            // The in-game map's extras (bbport.ini map_*; also in game: Insert or L3 + R3 › Other), off
            // unless chosen, as in Hunter's Atlas.
            Group(L.T("Map"));
            // The map's other settings show only while the map is on (as the HDR group does), folded.
            var mapRows = new StackPanel();
            void ShowMapRows() => mapRows.Visibility = S.Bool("map_enabled") ? Visibility.Visible : Visibility.Collapsed;
            ToggleRow(SymbolRegular.Map24, L.T("In-game map"),
                L.T("Hold Options / Start or press M in the game. The first time, the launcher makes the map from your game files (a few minutes, in the background)"),
                () => S.Bool("map_enabled"), v => { MapPrep.SetEnabled(S, v); ShowMapRows(); });
            Body.Children.Add(mapRows);
            ShowMapRows();
            // Folded under one row even while the map is on.
            var mapMore = Advanced(L.T("Map settings"), mapRows);
            var pickupKinds = new StackPanel();
            void ShowPickupKinds() => pickupKinds.Visibility = Ini.Flag("map_pickups") ? Visibility.Visible : Visibility.Collapsed;
            IniToggle(SymbolRegular.Box24, L.T("Pickups on the map"),
                L.T("Items still lying in the world, as coloured dots. Collected ones disappear; enemy drops and hidden items are not shown"),
                "map_pickups", mapMore, changed: ShowPickupKinds);
            mapMore.Children.Add(pickupKinds);
            // The four colours, folded: most players keep them all.
            var pickupColours = Advanced(L.T("Which pickups are shown"), pickupKinds);
            foreach (var (key, title) in new[]
                     {
                         ("map_pickups_healing", L.T("Blood Vials (red)")),
                         ("map_pickups_insight", L.T("Insight items (purple)")),
                         ("map_pickups_equipment", L.T("Weapons and attire (blue)")),
                         ("map_pickups_coldblood", L.T("Coldblood (gold)")),
                     })
            {
                ToggleRow(SymbolRegular.Circle24, title, null, () => Ini.Get(key, "1") == "1", v => Ini.Set(key, v ? "1" : "0"), pickupColours);
            }
            ShowPickupKinds();
            IniToggle(SymbolRegular.EyeOff24, L.T("Boss reveal"),
                L.T("An area's map stays hidden until its boss is dead (lamps you have lit always show)"), "map_boss_reveal", mapMore);
            ToggleRow(SymbolRegular.Location24, L.T("Map travel"),
                L.T("Select a lit lamp on the map and press again to travel there (not in boss fights, Chalice Dungeons or cutscenes)"),
                () => Ini.Get("map_travel", "1") == "1", v => Ini.Set("map_travel", v ? "1" : "0"), mapMore);
            ComboRow(SymbolRegular.ChatMultiple24, L.T("NPC conversation sites"),
                L.T("New dialogue only covers a few early conversations so far (Gilbert, Eileen's first ones)"),
                new Choice[] { new(L.T("All"), "all"), new(L.T("New dialogue only"), "new_dialogue"), new(L.T("None"), "none") },
                () => Ini.Get("map_npcs", "all"), v => Ini.Set("map_npcs", v), mapMore);

            Group("HDR");
            var hdrHint = WindowsHdr.AnyOn()
                ? L.T("The game's picture on an HDR screen, with brighter highlights. Applied when the game starts")
                : WindowsHdr.AnySupported()
                    ? L.T("Turn on Use HDR in Windows' display settings first (Settings › System › Display)")
                    : L.T("This display shows no HDR");
            // The HDR settings show only while HDR output is on.
            var hdrRows = new StackPanel();
            void ShowHdrRows() => hdrRows.Visibility = Ini.Flag("hdr") ? Visibility.Visible : Visibility.Collapsed;
            IniToggle(SymbolRegular.Hdr24, L.T("HDR output"), hdrHint, "hdr", changed: ShowHdrRows);
            Body.Children.Add(hdrRows);
            ShowHdrRows();
            ComboRow(SymbolRegular.Lightbulb24, L.T("HDR source"),
                "Native: highlights as bright as they are in the game's scene. Expanded: the SDR picture's bright parts made brighter. Native+: the light of the game's scene kept to the screen, tone mapped to your display's peak by Vanilla+ or PsychoV (its settings are in the in-game menu too); entering or leaving it needs a game restart",
                Choices.HdrMode, HdrMode, v => Ini.Set("hdr_mode", v), hdrRows,
                changed: RefreshNativePlusRows);
            SliderRow(SymbolRegular.BrightnessHigh24, L.T("Paper white"), L.T("How bright the game's white is, in nits. Range: 10–500"),
                10, 500, 1, () => ParseDouble(Ini.Get("hdr_paper_white", "200"), 200),
                v => Ini.Set("hdr_paper_white", v.ToString("0", System.Globalization.CultureInfo.InvariantCulture)),
                format: L.T("0' nits'"), into: hdrRows, valueWidth: 82);
            ToggleRow(SymbolRegular.Desktop24, L.T("Peak brightness from the display"),
                L.T("The peak Windows reports for the display the game is on (the Windows HDR Calibration app's, once it has run). Off: the value below"),
                () => Ini.Get("hdr_peak_auto", "1") != "0", v => Ini.Set("hdr_peak_auto", v ? "1" : "0"), hdrRows);
            SliderRow(SymbolRegular.WeatherSunny24, L.T("Peak brightness"), L.T("Your display's peak brightness, in nits, when it is not taken from the display. Range: 10–4000"),
                10, 4000, 10, () => ParseDouble(Ini.Get("hdr_peak", "1000"), 1000),
                v => Ini.Set("hdr_peak", v.ToString("0", System.Globalization.CultureInfo.InvariantCulture)),
                format: L.T("0' nits'"), into: hdrRows, valueWidth: 82);
            // The rows themselves (ComboRow returns its drop-down): the last one added to hdrRows.
            FrameworkElement LastHdrRow() => (FrameworkElement)hdrRows.Children[hdrRows.Children.Count - 1];
            ComboRow(SymbolRegular.Sparkle24, L.T("Highlight boost"), L.T("Off keeps the game's own look; higher makes lamps, fire and the sky brighter"),
                Choices.HdrBoost, () => Ini.Get("hdr_boost", "0.25"), v => Ini.Set("hdr_boost", v), hdrRows);
            _hdrBoostRow = LastHdrRow();
            ComboRow(SymbolRegular.Lightbulb24, L.T("Tone mapper"),
                "Native+ only. Vanilla+ (by souperman9, from his RenoDX Bloodborne mod): the game's image up to mid grey, brighter highlights up to your display's peak. PsychoV: RenoDX's PsychoV-30 with Vanilla+'s bloom; deeper blacks, softer highlights with the most detail near the peak. Its Vanilla+ Highlights and Hue Correction (in-game menu) take it towards Vanilla+'s brightness and hues. Also in the in-game menu, live",
                Choices.HdrToneMapper, () => Choices.HdrToneMapperValue(Ini.Get("hdr_tonemapper", "5")), v => Ini.Set("hdr_tonemapper", v), hdrRows);
            _hdrToneMapperRow = LastHdrRow();
            RefreshNativePlusRows();
            var hdrMore = Advanced(into: hdrRows);
            ComboRow(SymbolRegular.TextFont24, L.T("UI brightness"), L.T("Native source only: how bright the HUD, menus and subtitles are, against paper white"),
                Choices.HdrUiBrightness, () => Ini.Get("hdr_ui_brightness", "1"), v => Ini.Set("hdr_ui_brightness", v), hdrMore);
            ComboRow(SymbolRegular.Color24, L.T("UI colour"), L.T("Native source only: Vivid shows the HUD and menus with the colours a wide-gamut monitor gives SDR; Exact keeps sRGB's"),
                Choices.HdrUiColor, () => Ini.Get("hdr_ui_color", "1"), v => Ini.Set("hdr_ui_color", v), hdrMore);

            Group(L.T("Language"));
            SettingCombo(SymbolRegular.Translate24, L.T("Game language"), L.T("The game's own text and voices"), Choices.GameLanguages, "language");
            ComboRow(SymbolRegular.Keyboard24, L.T("In-game menu key"),
                L.T("The key that opens the port's settings menu while playing. Insert always works too; a key a game action uses is ignored in game. Applied on the next launch"),
                Choices.MenuKeys, () => Ini.Get("menu_key", "Insert"), v => Ini.Set("menu_key", v));
            SettingCombo(SymbolRegular.Keyboard24, L.T("In-game menu shortcut"),
                L.T("What opens the port's settings menu while playing. Applied on the next launch"), Choices.OverlayKeys, "overlay_keys");
        }
    }
}
