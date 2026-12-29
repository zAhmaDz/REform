// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Media.Imaging;

/// One choice of an option: the text shown and the settings it writes.
class Choice {
    public string Text;
    public Dictionary<string, object> Values = new Dictionary<string, object>();
    public Choice(string text, params object[] pairs) {
        Text = text;
        for (int i = 0; i < pairs.Length; i += 2) Values[(string)pairs[i]] = pairs[i + 1];
    }
}

class Option {
    public string Name, Hint;
    public List<Choice> Choices;
    /// Returns why the option can't be changed at the moment, or null.
    public Func<string> Locked = () => null;
    public Option(string name, string hint, params Choice[] choices) { Name = name; Hint = hint; Choices = choices.ToList(); }
}

class Launcher {
    static readonly string Root = AppDomain.CurrentDomain.BaseDirectory;
    static readonly string SettingsFile = Path.Combine(Root, "user", "deformers.json");
    static readonly string GameExe = Path.Combine(Root, "Deformers.exe");
    static readonly string GameFile = Path.Combine(Root, "game", "eboot.bin");

    Window window;
    StackPanel page;
    Dictionary<string, object> settings = new Dictionary<string, object>();
    Process game;
    readonly List<Action> refresh = new List<Action>();

    T Find<T>(string name) where T : class { return window.FindName(name) as T; }

    static Stream Resource(string name) { return Assembly.GetExecutingAssembly().GetManifestResourceStream(name); }

    // ---- Settings ----

    void Load() {
        try {
            var data = new JavaScriptSerializer().DeserializeObject(File.ReadAllText(SettingsFile)) as Dictionary<string, object>;
            if (data != null) settings = data;
        } catch (IOException) { } catch (ArgumentException) { }
        if (settings.Count == 0) {
            Apply(Native());
            Apply(FpsChoices().First(c => c.Text.StartsWith("Display")));
            Apply(Presets[1]);
        }
    }

    void Save() {
        var lines = settings.OrderBy(p => p.Key).Select(p => "  \"" + p.Key + "\": " + new JavaScriptSerializer().Serialize(p.Value));
        Directory.CreateDirectory(Path.GetDirectoryName(SettingsFile));
        string temporary = SettingsFile + ".new";
        File.WriteAllText(temporary, "{\n" + string.Join(",\n", lines) + "\n}\n", new UTF8Encoding(false));
        if (File.Exists(SettingsFile)) File.Replace(temporary, SettingsFile, null); else File.Move(temporary, SettingsFile);
    }

    void Apply(Choice choice) { foreach (var p in choice.Values) settings[p.Key] = p.Value; }

    static bool Same(object a, object b) {
        if (a is bool || b is bool || a is string || b is string) return Equals(a, b);
        return a != null && b != null && Math.Abs(Convert.ToDouble(a) - Convert.ToDouble(b)) < 0.001;
    }

    bool Matches(Choice choice) {
        return choice.Values.All(p => settings.ContainsKey(p.Key) && Same(settings[p.Key], p.Value));
    }

    // ---- Options ----

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct DisplayMode {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Device;
        public ushort SpecVersion, DriverVersion, Size, DriverExtra; public uint Fields;
        public int X, Y; public uint Orientation, FixedOutput;
        public short Color, Duplex, YResolution, TTOption, Collate;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Form;
        public ushort LogPixels; public uint BitsPerPel, Width, Height, Flags, Frequency;
        public uint A, B, C, D, E, F, G, H;
    }
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern bool EnumDisplaySettingsW(string device, int mode, ref DisplayMode result);

    static DisplayMode Display() {
        var mode = new DisplayMode(); mode.Size = (ushort)Marshal.SizeOf(typeof(DisplayMode));
        if (!EnumDisplaySettingsW(null, -1, ref mode) || mode.Width == 0) { mode.Width = 1920; mode.Height = 1080; mode.Frequency = 60; }
        return mode;
    }

    static Choice Size(uint w, uint h, string note) {
        return new Choice(w + " x " + h + note, "render_width", (int)w, "render_height", (int)h);
    }

    static Choice Native() {
        var d = Display();
        return Size(d.Width, d.Height, "  (your screen)");
    }

    static Choice[] Resolutions() {
        var d = Display();
        var sizes = new[] { new[] { 1280u, 720u }, new[] { 1600u, 900u }, new[] { 1920u, 1080u }, new[] { 2560u, 1440u }, new[] { 3200u, 1800u }, new[] { 3840u, 2160u } };
        return sizes.Where(s => s[0] != d.Width || s[1] != d.Height).Select(s => Size(s[0], s[1], s[0] == 3840 ? "  (4K)" : ""))
            .Concat(new[] { Native() }).OrderBy(c => (int)c.Values["render_width"] * (int)c.Values["render_height"]).ToArray();
    }

    static Choice[] FpsChoices() {
        int hz = (int)Display().Frequency;
        return new[] { 30, 60, 90, 120, 144, 165, 240 }.Where(f => f != hz).Select(f => new Choice(f + " fps", "fps_limit", f))
            .Concat(new[] { new Choice("Display rate, " + hz + " fps", "fps_limit", hz) }).OrderBy(c => (int)c.Values["fps_limit"])
            .Concat(new[] { new Choice("Unlimited", "fps_limit", 0) }).ToArray();
    }

    static Choice Preset(string name, bool msaa, int shadow, int cascade, double distance, int aa, double filter, bool volumetrics, int dof, bool flares) {
        return new Choice(name, "msaa", msaa, "temporal_aa", true, "shadow_resolution", shadow, "cascade_resolution", cascade, "shadow_distance", distance,
            "shadow_aa", aa, "shadow_filter", filter, "volumetrics", volumetrics, "depth_of_field", dof, "lens_flares", flares, "motion_blur", true, "bloom", true, "ambient_occlusion", true);
    }
    static readonly Choice[] Presets = {
        Preset("PS4", false, 512, 1024, 0.5, 2, 0.0, true, 2, false),
        Preset("High (PS4 Pro)", true, 768, 1536, 0.75, 2, 1.0, true, 3, true),
        Preset("Ultra", true, 1024, 2048, 1.0, 2, 1.0, true, 3, true),
    };

    static Option Switch(string name, string hint, string key) {
        return new Option(name, hint, new Choice("Off", key, false), new Choice("On", key, true));
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct DisplayDevice {
        public int Size;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Name;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Description;
        public uint Flags;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Id;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Key;
    }
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern bool EnumDisplayDevicesW(string device, uint index, ref DisplayDevice result, uint flags);

    static string DlssMissing() {
        if (!File.Exists(Path.Combine(Root, "nvngx_dlss.dll"))) return "nvngx_dlss.dll is missing next to the launcher.";
        for (uint i = 0; ; i++) {
            var device = new DisplayDevice(); device.Size = Marshal.SizeOf(typeof(DisplayDevice));
            if (!EnumDisplayDevicesW(null, i, ref device, 0)) return "Needs an NVIDIA GeForce RTX graphics card.";
            if (device.Description.Contains("NVIDIA") && device.Description.Contains("RTX")) return null;
        }
    }

    static string FsrMissing() {
        return File.Exists(Path.Combine(Root, "amd_fidelityfx_vk.dll")) ? null : "amd_fidelityfx_vk.dll is missing next to the launcher.";
    }

    bool IsSetTo(string name, object value) { return settings.ContainsKey(name) && Equals(settings[name], value); }

    Option[] DisplayOptions() {
        string dlssMissing = DlssMissing();
        var upscalers = new List<Choice> { new Choice("Off", "upscaler", "off") };
        if (dlssMissing == null) upscalers.Add(new Choice("NVIDIA DLSS", "upscaler", "dlss"));
        if (FsrMissing() == null) upscalers.Add(new Choice("AMD FSR", "upscaler", "fsr"));
        string upscalerHint = "Draws fewer pixels and rebuilds the full picture. " + (dlssMissing == null ? "DLSS looks best on your graphics card." : "FSR works on every graphics card. DLSS: " + dlssMissing);
        return new[] {
            new Option("Resolution", "How many pixels the game draws. The biggest effect on speed.", Resolutions()),
            new Option("Upscaling", upscalerHint, upscalers.ToArray()),
            new Option("Upscaling quality", "Native keeps all pixels, for the cleanest edges. Performance is the fastest.",
                new Choice("Native", "upscaler_mode", "native"), new Choice("Quality", "upscaler_mode", "quality"), new Choice("Balanced", "upscaler_mode", "balanced"), new Choice("Performance", "upscaler_mode", "performance")) { Locked = () => IsSetTo("upscaler", "off") ? "Turn on upscaling to choose." : null },
            new Option("Window mode", "Borderless is best for most screens.", new Choice("Borderless", "window_mode", "borderless"), new Choice("Fullscreen", "window_mode", "fullscreen"), new Choice("Window", "window_mode", "windowed")),
            new Option("Frame rate limit", "A limit your PC can always hold feels smoother than an unlimited one.", FpsChoices()),
            Switch("V-Sync", "Removes tearing, adds a little delay.", "vsync"),
            Switch("Show frame rate", "In the corner of the screen.", "show_fps"),
        };
    }

    Option[] QualityOptions() {
        Func<string> upscaling = () => IsSetTo("upscaler", "off") ? null : "Upscaling does this while it is on.";
        var options = new[] {
            new Option("Preset", "Sets everything below.", Presets),
            Switch("Edge smoothing (MSAA)", "Smoother edges on characters and scenery.", "msaa"),
            Switch("Temporal smoothing", "Calms flickering in motion.", "temporal_aa"),
            new Option("Shadow detail", "Sharpness of the shadows.", new Choice("PS4", "shadow_resolution", 512, "cascade_resolution", 1024), new Choice("High", "shadow_resolution", 768, "cascade_resolution", 1536), new Choice("Ultra", "shadow_resolution", 1024, "cascade_resolution", 2048)),
            new Option("Shadow distance", "How far away shadows are drawn.", new Choice("PS4", "shadow_distance", 0.5), new Choice("Far", "shadow_distance", 0.75), new Choice("Very far", "shadow_distance", 1.0)),
            Switch("Soft shadows", "Filters the edges of shadows.", "shadow_filter_on"),
            Switch("Volumetric light", "Light beams and fog.", "volumetrics"),
            Switch("Ambient occlusion", "Soft shading where surfaces meet.", "ambient_occlusion"),
            new Option("Depth of field", "Blurs what is out of focus.", new Choice("Off", "depth_of_field", 0), new Choice("Low", "depth_of_field", 1), new Choice("PS4", "depth_of_field", 2), new Choice("High", "depth_of_field", 3)),
            Switch("Motion blur", "", "motion_blur"),
            Switch("Bloom", "Glow around bright things.", "bloom"),
            Switch("Lens flares", "", "lens_flares"),
        };
        foreach (var option in options.Where(o => o.Choices[0].Values.Count == 1 && (o.Choices[0].Values.ContainsKey("msaa") || o.Choices[0].Values.ContainsKey("temporal_aa")))) option.Locked = upscaling;
        return options;
    }

    static Option[] ControlOptions() {
        return new[] {
            new Option("Button pictures", "Shown while you play with a gamepad.", new Choice("Xbox", "button_icons", "xbox"), new Choice("PlayStation", "button_icons", "playstation"), new Choice("Match my gamepad", "button_icons", "auto")),
            new Option("Player 1 in split screen", "With the keyboard as player 1, three gamepads are enough for four players.", new Choice("First gamepad", "keyboard_player", false), new Choice("Keyboard and mouse", "keyboard_player", true)),
        };
    }

    static Option[] GameOptions() {
        return new[] {
            new Option("Volume", "", Enumerable.Range(0, 11).Select(i => new Choice(i * 10 + " %", "volume", i * 10)).ToArray()),
            Switch("Detailed log", "Slower. Only for finding problems.", "detailed_log"),
        };
    }

    // ---- Pages ----

    void ShowOptions(string title, string hint, IEnumerable<Option> options) {
        Find<TextBlock>("PageTitle").Text = title; Find<TextBlock>("PageHint").Text = hint;
        page.Children.Clear(); refresh.Clear();
        foreach (var option in options) page.Children.Add(Row(option));
        foreach (var action in refresh) action();
    }

    FrameworkElement Row(Option option) {
        // The game takes a strength for this filter, the launcher only offers on and off.
        if (option.Choices[0].Values.ContainsKey("shadow_filter_on"))
            option.Choices = new List<Choice> { new Choice("Off", "shadow_filter", 0.0), new Choice("On", "shadow_filter", 1.0) };

        var row = new Grid { Margin = new Thickness(0, 5, 0, 5), MinHeight = 44 };
        row.ColumnDefinitions.Add(new ColumnDefinition()); row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(330) });
        var text = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 16, 0) };
        text.Children.Add(new TextBlock { Text = option.Name, FontWeight = FontWeights.SemiBold, FontSize = 16 });
        var hint = new TextBlock { Text = option.Hint, FontSize = 12.5, TextWrapping = TextWrapping.Wrap, Foreground = new SolidColorBrush(Color.FromRgb(0xB9, 0xAB, 0xDD)) };
        text.Children.Add(hint);
        row.Children.Add(text);

        var picker = new DockPanel { VerticalAlignment = VerticalAlignment.Center };
        var style = (Style)window.FindResource("Arrow");
        var back = new RepeatButton { Content = "\u25C0", Style = style, ToolTip = "Previous" };
        var next = new RepeatButton { Content = "\u25B6", Style = style, ToolTip = "Next" };
        System.Windows.Automation.AutomationProperties.SetName(back, option.Name + ", previous");
        System.Windows.Automation.AutomationProperties.SetName(next, option.Name + ", next");
        var value = new TextBlock { TextAlignment = TextAlignment.Center, VerticalAlignment = VerticalAlignment.Center, FontSize = 16 };
        DockPanel.SetDock(back, Dock.Left); DockPanel.SetDock(next, Dock.Right);
        picker.Children.Add(back); picker.Children.Add(next); picker.Children.Add(value);
        Grid.SetColumn(picker, 1); row.Children.Add(picker);

        Action<int> move = step => {
            int i = option.Choices.FindIndex(Matches);
            i = i < 0 ? (step > 0 ? 0 : option.Choices.Count - 1) : Math.Max(0, Math.Min(option.Choices.Count - 1, i + step));
            Apply(option.Choices[i]); TrySave();
            foreach (var action in refresh) action();
        };
        back.Click += (s, e) => move(-1); next.Click += (s, e) => move(1);
        refresh.Add(() => {
            int i = option.Choices.FindIndex(Matches);
            string locked = option.Locked();
            value.Text = i < 0 ? "Custom" : option.Choices[i].Text;
            back.IsEnabled = locked == null && i != 0; next.IsEnabled = locked == null && i != option.Choices.Count - 1;
            row.Opacity = locked == null ? 1 : 0.55;
            hint.Text = locked ?? option.Hint; hint.Visibility = hint.Text == "" ? Visibility.Collapsed : Visibility.Visible;
        });
        return row;
    }

    void AddNameBox() {
        var row = new Grid { Margin = new Thickness(0, 5, 0, 5), MinHeight = 44 };
        row.ColumnDefinitions.Add(new ColumnDefinition()); row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(330) });
        row.Children.Add(new TextBlock { Text = "Player name", FontWeight = FontWeights.SemiBold, FontSize = 16, VerticalAlignment = VerticalAlignment.Center });
        var box = new TextBox { Text = Convert.ToString(settings["player_name"]), MaxLength = 16, FontSize = 16, Padding = new Thickness(10, 6, 10, 6), VerticalAlignment = VerticalAlignment.Center,
            Background = new SolidColorBrush(Color.FromRgb(0x3A, 0x2A, 0x66)), Foreground = Brushes.White, CaretBrush = Brushes.White, BorderThickness = new Thickness(0) };
        System.Windows.Automation.AutomationProperties.SetName(box, "Player name");
        // The game's name service only knows these characters.
        box.TextChanged += (s, e) => {
            string clean = new string(box.Text.Where(c => c < 128 && (char.IsLetterOrDigit(c) || c == '-' || c == '_')).ToArray());
            if (clean != box.Text) { int at = box.CaretIndex; box.Text = clean; box.CaretIndex = Math.Min(at, clean.Length); return; }
            settings["player_name"] = clean == "" ? "Player" : clean; TrySave();
        };
        Grid.SetColumn(box, 1); row.Children.Add(box); page.Children.Insert(0, row);
    }

    void TrySave() {
        try { Save(); } catch (Exception e) { if (!(e is IOException || e is UnauthorizedAccessException)) throw; Status("Settings could not be saved: " + e.Message); }
    }

    void Status(string text) { Find<TextBlock>("Status").Text = text; }

    void CheckFiles() {
        bool ready = File.Exists(GameExe) && File.Exists(GameFile);
        bool setup = File.Exists(GameExe) && !File.Exists(GameFile);
        var button = Find<Button>("PlayButton");
        button.Content = unpacking != null ? "CANCEL" : setup ? "SET UP" : "PLAY";
        button.IsEnabled = (ready || setup) && game == null;
        if (unpacking != null) return;
        Status(game != null ? "The game is running." : ready ? "" : !File.Exists(GameExe) ? "Deformers.exe is missing next to the launcher." : "First, unpack your copy of the game.");
    }

    void Play() {
        TrySave();
        try {
            game = Process.Start(new ProcessStartInfo(GameExe) { WorkingDirectory = Root, UseShellExecute = false });
        } catch (System.ComponentModel.Win32Exception e) { Status("The game could not be started: " + e.Message); return; }
        CheckFiles();
        window.WindowState = WindowState.Minimized;
        game.EnableRaisingEvents = true;
        game.Exited += (s, e) => window.Dispatcher.BeginInvoke(new Action(() => {
            int code = game.ExitCode; game = null; CheckFiles(); window.WindowState = WindowState.Normal; window.Activate();
            if (code != 0) Status("The game stopped unexpectedly (0x" + code.ToString("X8") + "). Details are in user\\log.");
        }));
    }

    // ---- First start ----

    CancellationTokenSource unpacking;

    static string Pick(string title) {
        var dialog = new Microsoft.Win32.OpenFileDialog { Title = title, Filter = "PS4 package (*.pkg)|*.pkg" };
        return dialog.ShowDialog() == true ? dialog.FileName : null;
    }

    async void SetUp(string basePkg, string updatePkg) {
        if (basePkg == null) basePkg = Pick("Choose your Deformers game package");
        if (basePkg == null) return;
        if (updatePkg == null) updatePkg = Pick("Choose the 1.05 update package");
        if (updatePkg == null) return;
        unpacking = new CancellationTokenSource(); CheckFiles();
        var bar = Find<ProgressBar>("Progress"); bar.Value = 0; bar.Visibility = Visibility.Visible;
        double part = 0; string result = null;
        var timer = new System.Windows.Threading.DispatcherTimer { Interval = TimeSpan.FromMilliseconds(200) };
        timer.Tick += (s, e) => { bar.Value = part; Status(string.Format("Unpacking and checking the game, {0:0} %", part * 100)); };
        timer.Start();
        try {
            await Task.Run(() => Setup.Run(basePkg, updatePkg, Path.Combine(Root, "game"), (p, t) => part = p, unpacking.Token));
        } catch (OperationCanceledException) { result = "Canceled. Nothing is lost, you can start again.";
        } catch (Exception e) {
            var cause = e is AggregateException ? ((AggregateException)e).Flatten().InnerExceptions[0] : e;
            if (!(cause is SetupException || cause is IOException || cause is UnauthorizedAccessException || cause is InvalidDataException)) throw;
            result = cause is InvalidDataException ? "A package is damaged: " + cause.Message : cause.Message;
        }
        timer.Stop(); bar.Visibility = Visibility.Collapsed; unpacking = null;
        CheckFiles(); if (result != null) Status(result); else { Status("Ready to play."); ShowArt(); }
    }

    void ShowArt() {
        // The artwork belongs to the player's copy of the game and isn't part of the launcher.
        string art = Path.Combine(Root, "game", "sce_sys", "pic1.png");
        try { if (File.Exists(art)) using (var file = File.OpenRead(art)) Find<Image>("Art").Source = Picture(file); } catch (Exception e) { if (!(e is IOException || e is NotSupportedException)) throw; }
    }

    void AddTab(string name, Action show, bool selected) {
        var tab = new RadioButton { Content = name, GroupName = "Tabs", Style = (Style)window.FindResource("Tab") };
        tab.Checked += (s, e) => show();
        Find<StackPanel>("Tabs").Children.Add(tab);
        if (selected) tab.IsChecked = true;
    }

    static BitmapImage Picture(Stream stream) {
        var image = new BitmapImage(); image.BeginInit(); image.CacheOption = BitmapCacheOption.OnLoad; image.StreamSource = stream; image.EndInit(); image.Freeze(); return image;
    }

    void Run(string startPage) {
        window = (Window)XamlReader.Load(Resource("MainWindow.xaml"));
        page = Find<StackPanel>("Page");
        var logo = Picture(Resource("deformers.png")); Find<Image>("Logo").Source = logo; window.Icon = logo;
        ShowArt();

        var defaults = new Choice("", "window_mode", "borderless", "vsync", false, "show_fps", false, "volume", 100, "player_name", "Player", "detailed_log", false, "button_icons", "xbox", "keyboard_player", false, "upscaler", "off", "upscaler_mode", "quality");
        Load();
        foreach (var p in defaults.Values.Concat(Presets[1].Values).Concat(Native().Values).Concat(new[] { new KeyValuePair<string, object>("fps_limit", 0) }))
            if (!settings.ContainsKey(p.Key)) settings[p.Key] = p.Value;

        if ((IsSetTo("upscaler", "dlss") && DlssMissing() != null) || (IsSetTo("upscaler", "fsr") && FsrMissing() != null)) settings["upscaler"] = "off";
        AddTab("Display", () => ShowOptions("Display", "", DisplayOptions()), startPage == "display");
        AddTab("Quality", () => ShowOptions("Quality", "", QualityOptions()), startPage == "quality");
        AddTab("Controls", () => ShowOptions("Controls", "Keyboard, mouse and gamepads all work without setup. Keys can be changed in the game, under Options. Other players join in the main menu with the Menu button of their gamepad.", ControlOptions()), startPage == "controls");
        AddTab("Game", () => { ShowOptions("Game", "", GameOptions()); AddNameBox(); }, startPage == "game");
        Find<Button>("PlayButton").Click += (s, e) => {
            if (unpacking != null) unpacking.Cancel(); else if (File.Exists(GameFile)) Play(); else SetUp(null, null);
        };
        window.Closing += (s, e) => { if (unpacking != null) unpacking.Cancel(); };
        window.Activated += (s, e) => CheckFiles();
        CheckFiles();
        new Application().Run(window);
    }

    [STAThread]
    static void Main(string[] args) {
        if (args.Length == 4 && args[0] == "--unpack") {
            // DeformersLauncher.exe --unpack <game.pkg> <update.pkg> <folder>
            try { Setup.Run(args[1], args[2], args[3], (p, t) => { }, CancellationToken.None); }
            catch (Exception e) { File.WriteAllText(args[3] + ".error.txt", e.ToString()); Environment.Exit(1); }
            return;
        }
        new Launcher().Run(args.Length > 0 ? args[0] : "display");
    }
}
