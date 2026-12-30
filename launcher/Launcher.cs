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
    public string Name, Hint, Section;
    public List<Choice> Choices;
    /// Returns why the option can't be changed at the moment, or null.
    public Func<string> Locked = () => null;
    public Option(string name, string hint, params Choice[] choices) { Name = name; Hint = hint; Choices = choices.ToList(); }
}

partial class Launcher {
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
        if (!File.Exists(Path.Combine(Root, "reform_dlss.dll"))) return "reform_dlss.dll is missing next to the launcher.";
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
        var upscalers = new List<Choice> { new Choice("Off", "upscaler", "off", "frame_generation", "off") };
        if (dlssMissing == null) upscalers.Add(new Choice("NVIDIA DLSS", "upscaler", "dlss"));
        if (FsrMissing() == null) upscalers.Add(new Choice("AMD FSR", "upscaler", "fsr"));
        string upscalerHint = "Draws fewer pixels and rebuilds the full picture. " + (dlssMissing == null ? "DLSS looks best on your graphics card." : "FSR works on every graphics card. DLSS: " + dlssMissing);
        Func<string> needsUpscaler = () => IsSetTo("upscaler", "off") ? "Turn on upscaling to choose." : null;
        return new[] {
            new Option("Resolution", "How many pixels the game draws. The biggest effect on speed.", Resolutions()) { Section = "Screen" },
            new Option("Window", "Borderless is best for most screens.", new Choice("Borderless", "window_mode", "borderless"), new Choice("Fullscreen", "window_mode", "fullscreen"), new Choice("Window", "window_mode", "windowed")),
            new Option("Frame rate limit", "A limit your PC can always hold feels smoother than an unlimited one.", FpsChoices()),
            Switch("V-Sync", "Removes tearing, adds a little delay.", "vsync"),
            Switch("Show frame rate", "In the corner of the screen.", "show_fps"),
            new Option("Upscaling", upscalerHint, upscalers.ToArray()) { Section = "More speed" },
            new Option("Upscaling quality", "Native keeps all pixels, for the cleanest edges. Performance is the fastest.",
                new Choice("Native", "upscaler_mode", "native"), new Choice("Quality", "upscaler_mode", "quality"), new Choice("Balanced", "upscaler_mode", "balanced"), new Choice("Performance", "upscaler_mode", "performance")) { Locked = needsUpscaler },
            new Option("Frame generation", "AMD FSR adds a picture between every two, on any graphics card. Best above 60 fps. Pauses in split screen.",
                new Choice("Off", "frame_generation", "off"), new Choice("AMD FSR 2x", "frame_generation", "fsr")) { Locked = () => needsUpscaler() ?? FsrMissing() },
        };
    }

    Option[] QualityOptions() {
        Func<string> upscaling = () => IsSetTo("upscaler", "off") ? null : "Upscaling does this while it is on.";
        var options = new[] {
            new Option("Preset", "Sets everything below.", Presets) { Section = "Quality" },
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
            Switch("Look for updates", "Asks GitHub when the launcher starts. Nothing is installed without you.", "check_updates"),
            Switch("Detailed log", "Slower. Only for finding problems.", "detailed_log"),
        };
    }

    // ---- Program ----

    [STAThread]
    static void Main(string[] args) {
        if (args.Length == 4 && args[0] == "--unpack") {
            // DeformersLauncher.exe --unpack <game.pkg> <update.pkg> <folder>
            try { Setup.Run(args[1], args[2], args[3], (p, t) => { }, CancellationToken.None); }
            catch (Exception e) { File.WriteAllText(args[3] + ".error.txt", e.ToString()); Environment.Exit(1); }
            return;
        }
        // Two launchers of the same folder would overwrite each other's settings.
        bool first; string name = "DeformersLauncher " + Root.ToLowerInvariant().Replace('\\', '/');
        bool updated = args.Contains("--updated");
        using (var mutex = new Mutex(true, name, out first)) {
            // The launcher that installed an update closes while this one starts.
            if (updated && !first) try { first = mutex.WaitOne(20000); } catch (AbandonedMutexException) { first = true; }
            // The search for friends starts before the window runs, and has to come back to this thread.
            SynchronizationContext.SetSynchronizationContext(new System.Windows.Threading.DispatcherSynchronizationContext());
            if (first) new Launcher().Run(args.Length > 0 && !updated ? args[0] : "play", updated);
            else MessageBox.Show("The launcher is already open.", "REform");
        }
    }
}
