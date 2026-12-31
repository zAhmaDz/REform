// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;
using Path = System.IO.Path;

/// A little blob with eyes that look at the mouse.
class BlobView : Canvas {
    static readonly string[] Colors = { "#FFFFC83D", "#FFFF6B8B", "#FF37D3BE", "#FF7A57F0", "#FFFF8A3D", "#FF55B7FF", "#FF9BD94A", "#FFE76BE0" };
    readonly Ellipse[] pupils = new Ellipse[2];
    readonly double size;

    public BlobView(double size, string name, bool asleep = false, int color = -1) {
        this.size = size; Width = size; Height = size; IsHitTestVisible = false;
        int hash = name.ToLowerInvariant().Aggregate(7, (h, c) => (h * 31 + c) & 0xffffff);
        var tone = (Color)ColorConverter.ConvertFromString(Colors[(color < 0 ? hash : color) % Colors.Length]);
        var body = new System.Windows.Shapes.Path {
            Data = Geometry.Parse("M50,8 C76,6 95,28 94,56 C93,82 76,95 50,95 C24,95 7,82 6,56 C5,28 24,10 50,8 Z"), Stretch = Stretch.None,
            Fill = new LinearGradientBrush(tone, Color.FromRgb((byte)(tone.R * 0.7), (byte)(tone.G * 0.62), (byte)(tone.B * 0.75)), 65),
            RenderTransform = new ScaleTransform(size / 100, size / 100), Opacity = asleep ? 0.45 : 1 };
        Children.Add(body);
        for (int i = 0; i < 2; i++) {
            double x = size * (i == 0 ? 0.2 : 0.5), s = size * 0.3;
            var white = new Ellipse { Width = s, Height = asleep ? s * 0.18 : s, Fill = Brushes.White, Opacity = asleep ? 0.6 : 1 };
            SetLeft(white, x); SetTop(white, size * (asleep ? 0.46 : 0.3)); Children.Add(white);
            if (asleep) continue;
            pupils[i] = new Ellipse { Width = s * 0.46, Height = s * 0.46, Fill = new SolidColorBrush(Color.FromRgb(0x1C, 0x12, 0x30)) };
            Children.Add(pupils[i]);
        }
        Look(new Point(size / 2, size));
    }

    public void Look(Point at) {
        for (int i = 0; i < 2 && pupils[i] != null; i++) {
            double x = size * (i == 0 ? 0.35 : 0.65), y = size * 0.45, dx = at.X - x, dy = at.Y - y, d = Math.Max(1, Math.Sqrt(dx * dx + dy * dy)), r = size * 0.07 * Math.Min(1, d / size);
            SetLeft(pupils[i], x + dx / d * r - pupils[i].Width / 2); SetTop(pupils[i], y + dy / d * r - pupils[i].Height / 2);
        }
    }
}

partial class Launcher {
    static readonly string UserFolder = Path.Combine(Root, "user");
    static readonly FontFamily Icons = new FontFamily("Segoe Fluent Icons, Segoe MDL2 Assets");

    Online online;
    string shown;
    readonly Dictionary<string, RadioButton> tabs = new Dictionary<string, RadioButton>();

    // ---- Building blocks ----

    Brush Look(string name) { return (Brush)window.FindResource(name); }

    TextBlock Text(string text, double size = 14.5, bool bold = false, bool soft = false) {
        var t = new TextBlock { Text = text, FontSize = size, TextWrapping = TextWrapping.Wrap, FontWeight = bold ? FontWeights.SemiBold : FontWeights.Normal, VerticalAlignment = VerticalAlignment.Center };
        if (soft) t.Foreground = Look("Soft");
        return t;
    }

    Button MakeButton(string text, string style, Action click) {
        var b = new Button { Content = text, Style = (Style)window.FindResource(style) };
        b.Click += (s, e) => click(); return b;
    }

    Border Card(UIElement inside, Thickness? padding = null) {
        return new Border { Background = Look("Card"), BorderBrush = Look("Edge"), BorderThickness = new Thickness(1), CornerRadius = new CornerRadius(18), Padding = padding ?? new Thickness(22, 16, 22, 16), Margin = new Thickness(0, 0, 0, 14), Child = inside };
    }

    static StackPanel Stack(params UIElement[] parts) { var p = new StackPanel(); foreach (var x in parts) p.Children.Add(x); return p; }

    /// Something on the left that takes the space, and controls on the right.
    static Grid Sides(FrameworkElement left, FrameworkElement right, double width = double.NaN) {
        var g = new Grid(); g.ColumnDefinitions.Add(new ColumnDefinition()); g.ColumnDefinitions.Add(new ColumnDefinition { Width = double.IsNaN(width) ? GridLength.Auto : new GridLength(width) });
        left.Margin = new Thickness(left.Margin.Left, left.Margin.Top, 20, left.Margin.Bottom); left.VerticalAlignment = VerticalAlignment.Center; right.VerticalAlignment = VerticalAlignment.Center;
        g.Children.Add(left); Grid.SetColumn(right, 1); g.Children.Add(right); return g;
    }

    static UIElement Row(params FrameworkElement[] parts) {
        var p = new StackPanel { Orientation = Orientation.Horizontal };
        for (int i = 0; i < parts.Length; i++) { if (i > 0) parts[i].Margin = new Thickness(10, 0, 0, 0); p.Children.Add(parts[i]); }
        return p;
    }

    void Header(string title, string hint) {
        Find<TextBlock>("PageTitle").Text = title; Find<TextBlock>("PageTitle").Visibility = title == "" ? Visibility.Collapsed : Visibility.Visible;
        var h = Find<TextBlock>("PageHint"); h.Text = hint; h.Visibility = hint == "" ? Visibility.Collapsed : Visibility.Visible;
        Find<TextBlock>("PageTitle").Margin = new Thickness(0, 0, 0, hint == "" ? 14 : 0);
        page.Children.Clear(); refresh.Clear(); refreshOnline = null; Find<ScrollViewer>("Scroll").ScrollToTop();
    }

    void Refresh() { foreach (var action in refresh.ToArray()) action(); }

    // ---- Settings pages ----

    void ShowOptions(IEnumerable<Option> options) {
        StackPanel card = null;
        foreach (var option in options) {
            if (option.Section != null || card == null) {
                if (option.Section != null) page.Children.Add(new TextBlock { Text = option.Section, FontSize = 17, FontWeight = FontWeights.Bold, Margin = new Thickness(4, 4, 0, 8) });
                card = new StackPanel(); page.Children.Add(Card(card, new Thickness(22, 8, 22, 8)));
            }
            card.Children.Add(OptionRow(option));
        }
        Refresh();
    }

    FrameworkElement OptionRow(Option option) {
        // The game takes a strength for this filter, the launcher only offers on and off.
        if (option.Choices[0].Values.ContainsKey("shadow_filter_on"))
            option.Choices = new List<Choice> { new Choice("Off", "shadow_filter", 0.0), new Choice("On", "shadow_filter", 1.0) };

        var hint = Text(option.Hint, 12.5, false, true); var text = Stack(Text(option.Name, 15, true), hint);
        Action<Choice> choose = c => { Apply(c); TrySave(); Refresh(); };
        FrameworkElement control; Action<int> show; bool updating = false;
        var names = option.Choices.Select(c => c.Text).ToArray();
        if (names.Length == 2 && names[0] == "Off" && names[1] == "On") {
            var box = new CheckBox { Style = (Style)window.FindResource("Switch"), HorizontalAlignment = HorizontalAlignment.Right };
            box.Click += (s, e) => choose(option.Choices[box.IsChecked == true ? 1 : 0]);
            show = i => box.IsChecked = i == 1; control = box;
        } else if (names.Length <= 4 && names.Sum(n => n.Length + 3) < 48) {
            var bar = new Grid(); string group = Guid.NewGuid().ToString();
            foreach (var choice in option.Choices) {
                var c = choice; var b = new RadioButton { Content = c.Text, GroupName = group, Style = (Style)window.FindResource("Segment") };
                AutomationProperties.SetName(b, option.Name + ": " + c.Text);
                b.Checked += (s, e) => { if (!updating) choose(c); };
                // Longer words get more room.
                bar.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(c.Text.Length + 5, GridUnitType.Star) }); Grid.SetColumn(b, bar.Children.Count); bar.Children.Add(b);
            }
            show = i => { for (int k = 0; k < bar.Children.Count; k++) ((RadioButton)bar.Children[k]).IsChecked = k == i; };
            control = new Border { Background = Look("Field"), CornerRadius = new CornerRadius(12), Padding = new Thickness(3), Child = bar };
        } else {
            var box = new ComboBox(); foreach (var n in names) box.Items.Add(n);
            box.SelectionChanged += (s, e) => { if (!updating && box.SelectedIndex >= 0 && box.SelectedIndex < option.Choices.Count) choose(option.Choices[box.SelectedIndex]); };
            show = i => { if (i < 0 && box.Items.Count == option.Choices.Count) box.Items.Add("Custom"); else if (i >= 0 && box.Items.Count > option.Choices.Count) { box.SelectedIndex = i; box.Items.RemoveAt(option.Choices.Count); } box.SelectedIndex = i < 0 ? option.Choices.Count : i; };
            control = box;
        }
        AutomationProperties.SetName(control, option.Name); AutomationProperties.SetHelpText(control, option.Hint);
        var row = Sides(text, control, 350); row.MinHeight = 52; row.Margin = new Thickness(0, 5, 0, 5);
        refresh.Add(() => {
            updating = true; show(option.Choices.FindIndex(Matches)); updating = false;
            string locked = option.Locked(); control.IsEnabled = locked == null; control.Opacity = locked == null ? 1 : 0.4;
            hint.Text = locked ?? option.Hint; hint.Visibility = hint.Text == "" ? Visibility.Collapsed : Visibility.Visible;
        });
        return row;
    }

    void ShowGraphics() {
        Header("Graphics", "Pick a feel, or set every detail yourself below.");
        bool dlss = DlssMissing() == null, fsr = FsrMissing() == null; string upscaler = dlss ? "dlss" : "fsr";
        var row = new UniformGrid { Rows = 1, Margin = new Thickness(-6, 0, -6, 12) }; var d = Display(); int hz = (int)d.Frequency;
        Action<string, string, string, Action> add = (icon, name, about, set) => {
            var b = MakeButton("", "Tile", () => { set(); TrySave(); Refresh(); Status(name + " is set."); }); b.Margin = new Thickness(6, 0, 6, 0);
            b.Content = Stack(new TextBlock { Text = icon, FontFamily = Icons, FontSize = 24, Foreground = Look("Yellow") }, new TextBlock { Text = name, FontSize = 17, FontWeight = FontWeights.Bold, Margin = new Thickness(0, 6, 0, 2) }, Text(about, 12.5, false, true));
            AutomationProperties.SetName(b, name); row.Children.Add(b);
        };
        Action<int, string, string, string> set3 = (preset, up, mode, fg) => {
            Apply(Native()); Apply(Presets[preset]); settings["fps_limit"] = hz;
            bool can = dlss || fsr; settings["upscaler"] = can ? up : "off"; settings["upscaler_mode"] = mode; settings["frame_generation"] = can && fsr ? fg : "off";
        };
        add("\uE945", "Fastest", "High settings, upscaling and frame generation. For the smoothest picture.", () => set3(1, upscaler, "balanced", "fsr"));
        add("\uE73E", "Balanced", "Everything on Ultra with quality upscaling. Best for most.", () => set3(2, upscaler, "quality", "off"));
        add("\uE790", "Sharpest", "Everything on Ultra and all pixels drawn. For strong graphics cards.", () => set3(2, "off", "native", "off"));
        page.Children.Add(row);
        ShowOptions(DisplayOptions().Concat(QualityOptions()));
    }

    void ShowControls() {
        Header("Controls", "Keyboard, mouse and gamepads all work without setup.");
        ShowOptions(ControlOptions());
        var keys = new Grid(); for (int i = 0; i < 4; i++) keys.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(i % 2 == 0 ? 130 : 1, i % 2 == 0 ? GridUnitType.Pixel : GridUnitType.Star) });
        var list = new[] { "WASD", "Move", "Mouse", "Look around", "Space", "Jump, OK", "Left mouse", "Shoot", "Shift", "Grab", "Right mouse", "Charge", "Ctrl", "Shield", "Q", "Power", "R", "Ready in the lobby", "Esc", "Menu, back", "F11", "Window or full screen", "F12", "Screenshot" };
        for (int i = 0; i < list.Length; i += 2) {
            if (i % 4 == 0) keys.RowDefinitions.Add(new RowDefinition { Height = new GridLength(36) });
            var cap = new Border { Background = Look("Field"), CornerRadius = new CornerRadius(8), Padding = new Thickness(10, 3, 10, 4), HorizontalAlignment = HorizontalAlignment.Left, VerticalAlignment = VerticalAlignment.Center, Child = Text(list[i], 13, true) };
            var what = Text(list[i + 1]);
            foreach (var p in new[] { Tuple.Create((UIElement)cap, 0), Tuple.Create((UIElement)what, 1) }) { Grid.SetRow(p.Item1, i / 4); Grid.SetColumn(p.Item1, i / 2 % 2 * 2 + p.Item2); keys.Children.Add(p.Item1); }
        }
        page.Children.Add(new TextBlock { Text = "Keys", FontSize = 17, FontWeight = FontWeights.Bold, Margin = new Thickness(4, 4, 0, 8) });
        page.Children.Add(Card(Stack(keys, new TextBlock { Text = "Change them in the game, under Options. In split screen, other players join in the main menu with the Menu button of their gamepad.", TextWrapping = TextWrapping.Wrap, Foreground = Look("Soft"), FontSize = 12.5, Margin = new Thickness(0, 10, 0, 0) })));
    }

    void ShowGame() {
        Header("Game", "");
        var box = NameBox(null); page.Children.Add(Card(Sides(Stack(Text("Player name", 15, true), Text("Other players see it above your blob.", 12.5, false, true)), box, 350)));
        ShowOptions(GameOptions());
        Action<string, string, Action> link = (name, about, open) => page.Children.Add(Card(Sides(Stack(Text(name, 15, true), Text(about, 12.5, false, true)), MakeButton("Open", "Small", open))));
        link("Screenshots", "F12 takes one while you play.", () => OpenFolder(Path.Combine(UserFolder, "screenshots")));
        link("Game folder", "Everything of the port is in this one folder. Your outfits and settings are in user.", () => OpenFolder(Root));
        page.Children.Add(UpdateCard());
        page.Children.Add(MadeBy());
        page.Children.Add(Text("An unofficial fan project. Deformers was made by Ready at Dawn. This launcher contains no parts of the game, you need your own copy. With NVIDIA DLSS and AMD FidelityFX. NVIDIA, GeForce RTX and DLSS are trademarks of NVIDIA Corporation.", 12, false, true));
    }

    /// Who made the port, and where to find them.
    Border MadeBy() {
        Func<string, string, Action, Button> link = (site, name, open) => {
            var b = MakeButton("", "Small", open); b.Content = Stack(Text(site, 11.5, false, true), Text(name, 14, true)); b.Padding = new Thickness(16, 7, 16, 8); AutomationProperties.SetName(b, site + ": " + name); return b;
        };
        var discord = link("Discord", "xxahmad_gamesxx", () => { try { Clipboard.SetText("xxahmad_gamesxx"); Status("The Discord name is copied. Add it as a friend there."); } catch (COMException) { Status("The clipboard is in use, try again."); } });
        discord.ToolTip = "Copy the name";
        return Card(Sides(Stack(Text("PC port by _AhmaD_", 15, true), Text("Questions, bugs or a match? Say hi.", 12.5, false, true)), (FrameworkElement)Row(discord,
            link("GitHub", "zAhmaDz", () => OpenSite("https://github.com/zAhmaDz")), link("Twitter", "@AhmadThambtha", () => OpenSite("https://x.com/AhmadThambtha")))));
    }

    static void OpenSite(string address) { Process.Start(new ProcessStartInfo(address) { UseShellExecute = true }); }

    static void OpenFolder(string path) { Directory.CreateDirectory(path); Process.Start(new ProcessStartInfo(path) { UseShellExecute = true }); }

    TextBox NameBox(Action changed) {
        var box = new TextBox { Text = Convert.ToString(settings["player_name"]), MaxLength = 16, FontSize = 15.5 };
        AutomationProperties.SetName(box, "Player name");
        // The game's name service only knows these characters.
        box.TextChanged += (s, e) => {
            string clean = new string(box.Text.Where(c => c < 128 && (char.IsLetterOrDigit(c) || c == '-' || c == '_')).ToArray());
            if (clean != box.Text) { int at = box.CaretIndex; box.Text = clean; box.CaretIndex = Math.Min(at, clean.Length); return; }
            settings["player_name"] = clean == "" ? "Player" : clean; TrySave(); if (changed != null) changed();
        };
        return box;
    }

    // ---- Play ----

    /// The picture at the top. The lower half of the artwork is left out, it has the old name in it.
    FrameworkElement Hero() {
        var art = Find<Image>("Art").Source; var hero = new Grid { Height = 268 };
        hero.Children.Add(new Border { CornerRadius = new CornerRadius(22), Background = art == null ? Look("Violet") : new ImageBrush(art) { Viewbox = new Rect(0, 0, 1, 0.49), Stretch = Stretch.UniformToFill, AlignmentY = AlignmentY.Center } });
        var shade = new LinearGradientBrush { StartPoint = new Point(0, 1), EndPoint = new Point(0.6, 0) };
        shade.GradientStops.Add(new GradientStop(Color.FromArgb(0xF0, 0x1A, 0x0F, 0x33), 0)); shade.GradientStops.Add(new GradientStop(Color.FromArgb(0, 0x1A, 0x0F, 0x33), 1));
        hero.Children.Add(new Border { CornerRadius = new CornerRadius(22), Background = shade, BorderBrush = Look("Edge"), BorderThickness = new Thickness(1) });
        if (art == null) {
            var family = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, VerticalAlignment = VerticalAlignment.Bottom, Margin = new Thickness(0, 0, 24, 24) };
            double[] sizes = { 60, 86, 128, 96, 70 }; for (int i = 0; i < 5; i++) family.Children.Add(new BlobView(sizes[i], "", false, i) { VerticalAlignment = VerticalAlignment.Bottom, Margin = new Thickness(6, 0, 6, 0) });
            hero.Children.Add(family);
        }
        var words = Stack(new TextBlock { Text = "Let's roll", FontFamily = new FontFamily("Segoe UI Black"), FontSize = 42 }, Text("Up to eight blobs, one island, no rules.", 15.5));
        words.VerticalAlignment = VerticalAlignment.Bottom; words.HorizontalAlignment = HorizontalAlignment.Left; words.Margin = new Thickness(28, 0, 0, 22); hero.Children.Add(words);
        hero.Margin = new Thickness(0, 0, 0, 14); return hero;
    }

    static string MapFolder { get { return Path.Combine(UserFolder, "maps"); } }

    static string[] Maps() {
        try { return Directory.GetFiles(MapFolder, "*.json").Where(f => f.EndsWith(".json", StringComparison.OrdinalIgnoreCase)).Select(Path.GetFileNameWithoutExtension).OrderBy(n => n).ToArray(); }
        catch (IOException) { return new string[0]; } catch (UnauthorizedAccessException) { return new string[0]; }
    }

    void ShowPlay() {
        Header("", ""); if (release != null) page.Children.Add(UpdateCard()); page.Children.Add(Hero());

        var row = new UniformGrid { Rows = 1, Margin = new Thickness(-6, 0, -6, 14) };
        Action<string, string, string, Action> add = (icon, name, about, open) => {
            var b = MakeButton("", "Tile", open); b.Margin = new Thickness(6, 0, 6, 0); AutomationProperties.SetName(b, name);
            b.Content = Stack(new TextBlock { Text = icon, FontFamily = Icons, FontSize = 26, Foreground = Look("Yellow") }, new TextBlock { Text = name, FontSize = 18, FontWeight = FontWeights.Bold, Margin = new Thickness(0, 8, 0, 3) }, Text(about, 13, false, true));
            row.Children.Add(b);
        };
        add("\uE768", "On this PC", "Alone against dummies, or up to four in split screen.", () => MainButton());
        add("\uE716", "With friends", "Host a lobby or join a friend, wherever they live.", () => Go("friends"));
        add("\uE790", "Dress up", "Every shape, hat, face and taunt is yours.", () => Go("blobs"));
        page.Children.Add(row);

        page.Children.Add(Card(Sides(Stack(Text("Build your own maps", 15, true), Text("Press F6 in the main menu of the game. Arenas, obstacles, abilities, goals: put them wherever you want.", 14, false, true)),
            MakeButton("My maps", "Small", () => OpenFolder(MapFolder)))));

        var about2 = Text("", 14, false, true);
        refresh.Add(() => {
            string size = settings["render_width"] + " x " + settings["render_height"]; bool off = IsSetTo("upscaler", "off");
            int fps = Convert.ToInt32(settings["fps_limit"]);
            about2.Text = size + "   \u00B7   " + (off ? "no upscaling" : (IsSetTo("upscaler", "dlss") ? "DLSS " : "FSR ") + settings["upscaler_mode"]) + (IsSetTo("frame_generation", "off") ? "" : "   \u00B7   frame generation") + "   \u00B7   " + (fps == 0 ? "unlimited fps" : "up to " + fps + " fps");
        });
        page.Children.Add(Card(Sides(Stack(Text("Your graphics", 15, true), about2), MakeButton("Change", "Small", () => Go("graphics")))));
        page.Children.Add(MadeBy());
        Refresh();
    }

    // ---- Blobs ----

    int blobPlayer, blobSlot;

    void ShowBlobs() {
        Header("My blobs", "Dress your six blobs here, or in the Workshop of the game to see them in 3D.");
        var outfits = new Outfits(UserFolder, blobPlayer); bool running = game != null;
        if (running) page.Children.Add(Card(Text("The game is running and saves the outfits itself. Close it to change them here.", 14.5, true)));

        var players = new UniformGrid { Rows = 1, Width = 330 };
        for (int i = 0; i < 4; i++) { int p = i; var b = new RadioButton { Content = "Player " + (i + 1), GroupName = "BlobPlayer", Style = (Style)window.FindResource("Segment"), IsChecked = i == blobPlayer }; b.Checked += (s, e) => { blobPlayer = p; ShowBlobs(); }; players.Children.Add(b); }
        page.Children.Add(Card(Sides(Stack(Text("Whose blobs?", 15, true), Text("Every player in split screen has their own.", 12.5, false, true)), new Border { Background = Look("Field"), CornerRadius = new CornerRadius(12), Padding = new Thickness(3), Child = players }), new Thickness(22, 12, 22, 12)));

        var slots = new UniformGrid { Rows = 1, Margin = new Thickness(-5, 0, -5, 14) };
        for (int i = 0; i < 6; i++) {
            int slot = i; var form = outfits.Form(i); string name = form == null ? "Blob " + (i + 1) : form.Name;
            var b = MakeButton("", "Tile", () => { blobSlot = slot; ShowBlobs(); }); b.Margin = new Thickness(5, 0, 5, 0); b.Padding = new Thickness(6, 12, 6, 12); AutomationProperties.SetName(b, name + (i == blobSlot ? ", selected" : ""));
            if (i == blobSlot) b.Background = Look("Violet");
            var label = Text(name.Split('(')[0].Trim(), 13, true); label.TextAlignment = TextAlignment.Center; label.TextTrimming = TextTrimming.CharacterEllipsis; label.TextWrapping = TextWrapping.NoWrap; label.Margin = new Thickness(0, 6, 0, 0);
            b.Content = Stack(new BlobView(56, name, false, i) { HorizontalAlignment = HorizontalAlignment.Center }, label); slots.Children.Add(b);
        }
        page.Children.Add(slots);

        var card = new StackPanel(); page.Children.Add(Card(card, new Thickness(22, 10, 22, 10)));
        foreach (var part in new[] { "form|Shape", "face|Face", "head|Hat", "back|Back", "taunt|Taunt", "emote|Left emote", "emote2|Right emote", "tag|Tag" }) {
            string kind = part.Split('|')[0], name = part.Split('|')[1]; var items = Outfits.Items.Where(x => x.Kind == (kind == "emote2" ? "emote" : kind)).OrderBy(x => x.Name).ToList();
            if (kind != "form") items.Insert(0, new Item { Key = "", Name = "None" });
            string now = outfits.Get(blobSlot, kind);
            if (items.All(x => x.Key != now)) items.Add(new Item { Key = now, Name = "From the game" });
            var box = new ComboBox { ItemsSource = items, SelectedItem = items.First(x => x.Key == now), IsEnabled = !running }; AutomationProperties.SetName(box, name);
            box.SelectionChanged += (s, e) => { outfits.Set(blobSlot, kind, ((Item)box.SelectedItem).Key); SaveOutfits(outfits); if (kind == "form") ShowBlobs(); };
            var line = Sides(Text(name, 15, true), box, 350); line.Margin = new Thickness(0, 4, 0, 4); card.Children.Add(line);
        }
        var shuffle = MakeButton("Surprise me", "Main", () => { outfits.Shuffle(blobSlot, new Random()); SaveOutfits(outfits); ShowBlobs(); }); shuffle.IsEnabled = !running; shuffle.HorizontalAlignment = HorizontalAlignment.Right; shuffle.Margin = new Thickness(0, 8, 0, 6);
        card.Children.Add(shuffle);
        ShowOptions(new[] { Switch("Unlock everything", "All shapes, hats, faces, taunts and tags are free in the Workshop.", "unlock_everything") });
    }

    void SaveOutfits(Outfits outfits) {
        try { outfits.Save(); Status("Outfit saved."); } catch (Exception e) { if (!(e is IOException || e is UnauthorizedAccessException)) throw; Status("The outfit could not be saved: " + e.Message); }
    }

    // ---- Friends ----

    Action refreshOnline;

    void ShowFriends() {
        Header("Friends", "One of you hosts, the others join. No server, no account.");
        if (!online.Enabled) {
            var how = Stack(new BlobView(90, "friends") { HorizontalAlignment = HorizontalAlignment.Left, Margin = new Thickness(0, 0, 0, 12) }, Text("Play together over the internet", 19, true),
                new TextBlock { TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 6, 0, 16), LineHeight = 22, Text = "Add friends by name, and join when one of them hosts. To find each other, the launcher uses the public address book of BitTorrent. Nothing is downloaded or shared there.\n\nGood to know: while you host, anybody who knows your full name can look up the internet address of your home, as with every game hosted by a player. Give the name to friends only. When you host, the launcher also asks your router to let players in, and closes that when the game ends." });
            var go = MakeButton("Go online", "Main", () => { online.Enabled = true; online.Save(); online.StartSearch(); ShowFriends(); }); go.HorizontalAlignment = HorizontalAlignment.Left; go.FontSize = 17; how.Children.Add(go);
            page.Children.Add(Card(how, new Thickness(28))); AddDirect(); return;
        }

        var tag = Text("#" + online.Tag, 17, true); tag.Foreground = Look("Yellow");
        var name = NameBox(null); name.Width = 170;
        Button copy = null; copy = MakeButton("Copy", "Small", () => { try { Clipboard.SetText(online.Me); Status(online.Me + " is copied. Send it to your friends."); } catch (COMException) { Status("The clipboard is in use, try again."); } });
        page.Children.Add(Card(Sides(Stack(Text("You are", 15, true), Text("Friends add you with this full name.", 12.5, false, true)), (FrameworkElement)Row(name, tag, copy))));

        var hostText = Text("", 12.5, false, true); var hostTitle = Text("", 19, true); var hostBlob = new Border();
        var host = MakeButton("Host a match", "Main", () => { if (online.Hosting) online.StopHosting(); else Launch("host", null); }); host.FontSize = 16;
        var info = Stack(hostTitle, hostText); var left = new Grid(); left.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto }); left.ColumnDefinitions.Add(new ColumnDefinition());
        hostBlob.Margin = new Thickness(0, 0, 18, 0); info.VerticalAlignment = VerticalAlignment.Center; left.Children.Add(hostBlob); Grid.SetColumn(info, 1); left.Children.Add(info);
        var hostCard = Stack(Sides(left, host)); var maps = Maps();
        if (maps.Length > 0) {
            const string Usual = "Choose in the lobby";
            var map = new ComboBox { ItemsSource = new[] { Usual }.Concat(maps).ToArray(), IsEnabled = game == null }; AutomationProperties.SetName(map, "Map");
            int at = Array.IndexOf(maps, Convert.ToString(settings["online_map"])); map.SelectedIndex = at + 1;
            map.SelectionChanged += (s, e) => { settings["online_map"] = map.SelectedIndex > 0 ? maps[map.SelectedIndex - 1] : ""; TrySave(); };
            var line = Sides(Stack(Text("Map", 15, true), Text("Your own maps from the map creator work online too.", 12.5, false, true)), map, 260); line.Margin = new Thickness(0, 14, 0, 0); hostCard.Children.Add(line);
        }
        page.Children.Add(Card(hostCard));

        page.Children.Add(new TextBlock { Text = "Your friends", FontSize = 17, FontWeight = FontWeights.Bold, Margin = new Thickness(4, 4, 0, 8) });
        var list = new StackPanel(); page.Children.Add(list);
        var add = new TextBox { MaxLength = 21 }; AutomationProperties.SetName(add, "Full name of a friend, like Blobby#1234"); var wrong = Text("Add a friend by full name, like Blobby#1234", 12.5, false, true);
        Action adding = () => { string problem = online.Add(add.Text); if (problem == null) { Status(add.Text.Trim() + " is on your list."); add.Text = ""; wrong.Text = "Add a friend by full name, like Blobby#1234"; } else wrong.Text = problem; };
        add.KeyDown += (s, e) => { if (e.Key == Key.Enter) adding(); }; add.Width = 220;
        page.Children.Add(Card(Sides(Stack(Text("Add a friend", 15, true), wrong), (FrameworkElement)Row(add, MakeButton("Add", "Small", adding)))));
        AddDirect();
        ShowOptions(new[] {
            new Option("Players on this PC", "They press the Menu button of their gamepad in the main menu. The lobby opens when all of them are in.",
                new Choice("1", "sofa_players", 1), new Choice("2", "sofa_players", 2), new Choice("3", "sofa_players", 3), new Choice("4", "sofa_players", 4)),
            Switch("Open my router while I host", "Lets friends from the internet in. The game closes it again. Turn it off if you have opened UDP port 47017 yourself.", "open_router") });
        var off = MakeButton("Go offline", "Small", () => { online.StopHosting(); online.StopSearch(); online.Enabled = false; online.Save(); ShowFriends(); }); off.HorizontalAlignment = HorizontalAlignment.Left; off.Margin = new Thickness(0, 0, 0, 10); page.Children.Add(off);

        refreshOnline = () => {
            bool hosting = online.Hosting;
            host.Content = "Host a match"; host.IsEnabled = game == null; name.IsEnabled = !hosting; hostBlob.Child = new BlobView(58, online.Me);
            hostTitle.Text = opening ? "The game is starting" : hosting ? "Your lobby is open" : "Start a lobby for your friends";
            hostText.Text = opening ? "Friends can see your lobby as soon as it is open." : !hosting ? "You choose the map and mode, they join from their launcher. Windows may ask once whether to allow it: say yes." :
                online.Problem ?? (online.Announced ? "Friends can see it now. " + (online.Guests > 0 ? online.Guests + (online.Guests == 1 ? " friend is" : " friends are") + " knocking. " : "") + "Keep this launcher open while you play." : "Telling the address book where you are...");
            list.Children.Clear();
            foreach (var friend in online.Friends.OrderByDescending(f => f.Hosting).ThenBy(f => f.Name)) {
                var f = friend; var join = MakeButton("Join", f.Hosting ? "Main" : "Small", () => Launch("join", f)); join.IsEnabled = f.Hosting && game == null; AutomationProperties.SetName(join, "Join " + f.Name);
                var remove = MakeButton("\uE711", "Small", () => online.Remove(f)); remove.FontFamily = Icons; remove.FontSize = 12; remove.Padding = new Thickness(12, 11, 12, 11); remove.ToolTip = "Remove from the list"; AutomationProperties.SetName(remove, "Remove " + f.Name);
                var words = Stack(Text(f.Name, 16, true), Text(!f.Hosting ? "Not hosting" : f.Home != null ? "Hosting in your home network" : f.BehindRouter ? "On your internet connection, but behind another router. If you can't get in, host yourself and let them join" : "Hosting now", 12.5, false, true)); if (f.Hosting) ((TextBlock)words.Children[1]).Foreground = Look("Yellow");
                words.Margin = new Thickness(14, 0, 0, 0); words.VerticalAlignment = VerticalAlignment.Center;
                list.Children.Add(Card(Sides((FrameworkElement)Row(new BlobView(46, f.Name, !f.Hosting), words), (FrameworkElement)Row(join, remove)), new Thickness(20, 11, 20, 11)));
            }
            if (online.Friends.Count == 0) list.Children.Add(Card(Text("Nobody here yet. Send your name to a friend and add theirs below.", 14.5, false, true)));
            else if (online.Problem != null && !hosting) list.Children.Add(Card(Text(online.Problem, 13.5, false, true)));
        };
        refreshOnline(); online.StartSearch();
    }

    void AddDirect() {
        var box = new TextBox { Width = 220, MaxLength = 21 }; AutomationProperties.SetName(box, "Address of the host");
        var hint = Text("If a friend doesn't show up: both install the same free network app (Tailscale, ZeroTier or Radmin VPN), then type in the host's address from it.", 12.5, false, true);
        Action join = () => { string address = Online.Address(box.Text); if (address == null) hint.Text = "An address looks like 100.101.102.103"; else Launch("join", null, address); };
        box.KeyDown += (s, e) => { if (e.Key == Key.Enter) join(); };
        var direct = Stack(Sides(Stack(Text("Join by address", 15, true), hint), (FrameworkElement)Row(box, MakeButton("Join", "Small", join))));
        var mine = Online.HomeAddresses(); if (mine.Length > 0) { var t = Text("Addresses of this PC: " + string.Join(",  ", mine.Take(5)), 12.5, false, true); t.Margin = new Thickness(0, 8, 0, 0); direct.Children.Add(t); }
        page.Children.Add(Card(direct));
    }

    // ---- Start ----

    void TrySave() {
        try { Save(); } catch (Exception e) { if (!(e is IOException || e is UnauthorizedAccessException)) throw; Status("Settings could not be saved: " + e.Message); }
    }

    void Status(string text) { Find<TextBlock>("Status").Text = text; }

    void CheckFiles() {
        bool ready = File.Exists(GameExe) && File.Exists(GameFile);
        bool setup = File.Exists(GameExe) && !File.Exists(GameFile);
        var button = Find<Button>("PlayButton");
        button.Content = unpacking != null || updating != null ? "CANCEL" : setup ? "SET UP" : game != null ? "PLAYING" : "PLAY";
        button.IsEnabled = updating != null ? !installing : (ready || setup) && game == null;
        if (unpacking != null || updating != null) return;
        if (game != null) Status("The game is running."); else if (!File.Exists(GameExe)) Status("Deformers.exe is missing next to the launcher."); else if (!ready) Status("First, unpack your copy of the game.");
    }

    void MainButton() {
        if (installing) return;
        if (unpacking != null) unpacking.Cancel(); else if (updating != null) updating.Cancel(); else if (File.Exists(GameFile)) Launch("local", null); else SetUp(null, null);
    }

    void Launch(string how, Friend friend, string address = null) {
        if (game != null) { Status("The game is already running."); return; }
        if (updating != null) { Status("Wait for the update, or cancel it."); return; }
        if (!File.Exists(GameFile)) { CheckFiles(); return; }
        settings["online_host"] = how == "host"; settings["online_upnp"] = how == "host" && !IsSetTo("open_router", false);
        settings["online_join"] = how == "join" ? address ?? friend.Address : "";
        settings["online_players"] = how == "local" ? 1 : settings["sofa_players"];
        string log = Path.Combine(UserFolder, "log", "online.txt");
        try { File.Delete(log); } catch (IOException) { } catch (UnauthorizedAccessException) { }
        TrySave();
        try {
            game = Process.Start(new ProcessStartInfo(GameExe) { WorkingDirectory = Root, UseShellExecute = false });
        } catch (System.ComponentModel.Win32Exception e) { Status("The game could not be started: " + e.Message); return; }
        if (how == "host") HostWhenOpen(game, log); else if (friend != null) online.Knock(friend);
        online.StopSearch(); Watch(); window.WindowState = WindowState.Minimized;
    }

    bool opening;

    /// Friends only see the match when the game has its lobby open.
    void HostWhenOpen(Process process, string log) {
        opening = true;
        var timer = new System.Windows.Threading.DispatcherTimer { Interval = TimeSpan.FromSeconds(1) };
        timer.Tick += (s, e) => {
            if (game != process) { timer.Stop(); opening = false; return; }
            try {
                using (var reader = new StreamReader(new FileStream(log, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete)))
                    if (!reader.ReadToEnd().Contains("The lobby is open")) return;
            } catch (IOException) { return; } catch (UnauthorizedAccessException) { return; }
            timer.Stop(); opening = false; online.StartHosting();
        };
        timer.Start();
    }

    void Watch() {
        CheckFiles(); if (refreshOnline != null) refreshOnline(); else if (shown == "blobs") ShowBlobs();
        game.EnableRaisingEvents = true;
        var process = game;
        process.Exited += (s, e) => window.Dispatcher.BeginInvoke(new Action(() => {
            int code = process.ExitCode; game = null; online.StopHosting(); online.StopJoining(); CheckFiles();
            Status(code == 0 ? "" : "The game stopped unexpectedly (0x" + code.ToString("X8") + "). Details are in user\\log.");
            Go(shown); window.WindowState = WindowState.Normal; window.Activate();
        }));
    }

    /// The game may still be running from before.
    void FindGame() {
        foreach (var p in Process.GetProcessesByName("Deformers")) {
            try { if (string.Equals(p.MainModule.FileName, GameExe, StringComparison.OrdinalIgnoreCase)) { game = p; Watch(); return; } }
            catch (System.ComponentModel.Win32Exception) { } catch (InvalidOperationException) { }
        }
    }

    // ---- Updates ----

    readonly Updater updater = new Updater(Root, Assembly.GetExecutingAssembly().Location, Environment.GetEnvironmentVariable("REFORM_UPDATE_TEST"));
    Updater.Release release;
    CancellationTokenSource updating;
    bool installing, looking;
    string updateNote;

    Border UpdateCard() {
        string title = release == null ? "REform " + Updater.Name(Updater.Current) : "REform " + Updater.Name(release.Version) + " is here";
        string about = release == null ? updateNote ?? "Updates of the port come from its GitHub page." : string.Format("You have {0}. {1:0} MB, your game, settings and blobs stay as they are.", Updater.Name(Updater.Current), release.Size / 1e6);
        Button main = MakeButton(release == null ? "Check for updates" : "Update now", release == null ? "Small" : "Main", () => { if (release == null) LookForUpdate(true); else Update(); });
        main.IsEnabled = !looking && updating == null;
        var news = MakeButton(release == null ? "All versions" : "What's new", "Small", () => OpenSite(release == null ? Updater.Page : Updater.Page + "/tag/" + release.Tag));
        var card = Card(Sides(Stack(Text(title, 15, true), Text(about, 12.5, false, true)), (FrameworkElement)Row(news, main)));
        if (release != null) card.BorderBrush = Look("Yellow");
        return card;
    }

    /// Shows the page again if the card on it has changed.
    void ShowUpdate() { if (shown == "play" || shown == "game") { var scroll = Find<ScrollViewer>("Scroll"); double at = scroll.VerticalOffset; Go(shown); scroll.ScrollToVerticalOffset(at); } }

    async void LookForUpdate(bool asked) {
        if (looking || updating != null) return;
        looking = true; if (asked) { updateNote = "Looking..."; ShowUpdate(); }
        try { release = await Task.Run(() => updater.Check()); updateNote = "This is the newest version."; }
        catch (UpdateException e) { updateNote = asked ? e.Message : null; }
        looking = false; if (asked || release != null) ShowUpdate();
    }

    async void Update() {
        if (updating != null || release == null) return;
        if (game != null) { Status("Close the game first, then update."); return; }
        if (unpacking != null) { Status("Wait until your game is unpacked."); return; }
        updating = new CancellationTokenSource(); ShowUpdate(); CheckFiles();
        var bar = Find<ProgressBar>("Progress"); bar.Value = 0; bar.Visibility = Visibility.Visible;
        double part = 0; string result = null; bool done = false;
        var timer = new System.Windows.Threading.DispatcherTimer { Interval = TimeSpan.FromMilliseconds(200) };
        timer.Tick += (s, e) => { if (!installing) { bar.Value = part; Status(string.Format("Downloading the update, {0:0} %", part * 100)); } };
        timer.Start();
        try {
            await Task.Run(() => updater.Download(release, p => part = p, updating.Token));
            installing = true; CheckFiles(); Status("Installing the update.");
            await Task.Run(() => updater.Install()); done = true;
            Process.Start(new ProcessStartInfo(Assembly.GetExecutingAssembly().Location, "--updated") { WorkingDirectory = Root, UseShellExecute = false });
        } catch (OperationCanceledException) { result = "Canceled. You still have " + Updater.Name(Updater.Current) + "."; }
        catch (UpdateException e) { result = e.Message; }
        catch (System.ComponentModel.Win32Exception) { result = "The update is installed. Close the launcher and start it again."; }
        timer.Stop(); bar.Visibility = Visibility.Collapsed; installing = false; updating = null;
        if (done && result == null) { window.Close(); return; }
        if (done) release = null;
        CheckFiles(); ShowUpdate(); Status(result);
    }

    // ---- First start ----

    CancellationTokenSource unpacking;

    static string Pick(string title) {
        var dialog = new Microsoft.Win32.OpenFileDialog { Title = title, Filter = "PS4 package (*.pkg)|*.pkg" };
        return dialog.ShowDialog() == true ? dialog.FileName : null;
    }

    async void SetUp(string basePkg, string updatePkg) {
        if (updating != null) return;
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

    static BitmapImage Picture(Stream stream) {
        var image = new BitmapImage(); image.BeginInit(); image.CacheOption = BitmapCacheOption.OnLoad; image.StreamSource = stream; image.EndInit(); image.Freeze(); return image;
    }

    // ---- Window ----

    void AddTab(string id, string icon, string name, Action show) {
        var tab = new RadioButton { Content = name, Tag = icon, GroupName = "Tabs", Style = (Style)window.FindResource("Tab") };
        AutomationProperties.SetName(tab, name);
        tab.Checked += (s, e) => { bool moved = shown != id; shown = id; if (id != "friends") online.StopSearch(); show(); if (moved) Appear(); };
        tabs[id] = tab; Find<StackPanel>("Tabs").Children.Add(tab);
    }

    /// The new page slides in a little, unless Windows is set to show no animations.
    void Appear() {
        if (!SystemParameters.ClientAreaAnimation) return;
        var slide = new TranslateTransform(); page.RenderTransform = slide; var ease = new CubicEase { EasingMode = EasingMode.EaseOut };
        slide.BeginAnimation(TranslateTransform.YProperty, new DoubleAnimation(14, 0, TimeSpan.FromSeconds(0.22)) { EasingFunction = ease });
        page.BeginAnimation(UIElement.OpacityProperty, new DoubleAnimation(0, 1, TimeSpan.FromSeconds(0.18)));
    }

    void Go(string id) {
        if (!tabs.ContainsKey(id)) id = "play";
        if (tabs[id].IsChecked == true) tabs[id].IsChecked = false;
        tabs[id].IsChecked = true;
    }

    [DllImport("dwmapi.dll")] static extern int DwmSetWindowAttribute(IntPtr window, int what, ref int value, int size);

    static IEnumerable<BlobView> Blobs(DependencyObject inside) {
        for (int i = 0; i < VisualTreeHelper.GetChildrenCount(inside); i++) {
            var child = VisualTreeHelper.GetChild(inside, i); if (child is BlobView) yield return (BlobView)child; else foreach (var b in Blobs(child)) yield return b;
        }
    }

    /// Saves a picture of every page to the folder in DEFORMERS_LAUNCHER_PICTURES, for checking the design.
    void TakePictures() {
        string folder = Environment.GetEnvironmentVariable("DEFORMERS_LAUNCHER_PICTURES");
        if (string.IsNullOrEmpty(folder)) return;
        window.ContentRendered += async (s, e) => {
            var content = (FrameworkElement)window.Content;
            foreach (var id in tabs.Keys.ToArray()) {
                Go(id); await Task.Delay(id == "friends" ? 6000 : 300);
                var scroll = Find<ScrollViewer>("Scroll");
                for (int part = 0; part < 4; part++) {
                    scroll.ScrollToVerticalOffset(part * scroll.ViewportHeight); window.UpdateLayout();
                    var picture = new RenderTargetBitmap((int)content.ActualWidth, (int)content.ActualHeight, 96, 96, PixelFormats.Pbgra32);
                    var back = new DrawingVisual();
                    using (var d = back.RenderOpen()) { var area = new Rect(0, 0, content.ActualWidth, content.ActualHeight); d.DrawRectangle(window.Background, null, area); d.DrawRectangle(new VisualBrush(content) { Stretch = Stretch.None, AlignmentX = AlignmentX.Left, AlignmentY = AlignmentY.Top }, null, area); }
                    picture.Render(back);
                    var png = new PngBitmapEncoder(); png.Frames.Add(BitmapFrame.Create(picture));
                    using (var file = File.Create(Path.Combine(folder, id + part + ".png"))) png.Save(file);
                    if ((part + 1) * scroll.ViewportHeight >= scroll.ExtentHeight) break;
                }
            }
            window.Close();
        };
    }

    void Run(string startPage, bool updated) {
        bool undone = false;
        try { undone = updater.Recover(); } catch (Exception e) { if (!(e is IOException || e is UnauthorizedAccessException)) throw; MessageBox.Show("An interrupted update could not be undone. Close the game and start the launcher again.\n\n" + e.Message, "REform"); return; }
        Task.Run(() => updater.Clean());
        window = (Window)XamlReader.Load(Resource("MainWindow.xaml"));
        page = Find<StackPanel>("Page");
        Find<Image>("Logo").Source = Picture(Resource("logo.png")); window.Icon = Picture(Resource("deformers.png"));
        Outfits.LoadItems(Resource("items.txt")); ShowArt();

        var defaults = new Choice("", "window_mode", "borderless", "vsync", false, "show_fps", false, "volume", 100, "player_name", "Player", "detailed_log", false, "button_icons", "xbox", "keyboard_player", false, "upscaler", "off", "upscaler_mode", "quality", "frame_generation", "off", "unlock_everything", true, "check_updates", true, "open_router", true, "sofa_players", 1, "online_map", "");
        Load();
        foreach (var p in defaults.Values.Concat(Presets[1].Values).Concat(Native().Values).Concat(new[] { new KeyValuePair<string, object>("fps_limit", 0) }))
            if (!settings.ContainsKey(p.Key)) settings[p.Key] = p.Value;
        if ((IsSetTo("upscaler", "dlss") && DlssMissing() != null) || (IsSetTo("upscaler", "fsr") && FsrMissing() != null)) settings["upscaler"] = "off";
        if (IsSetTo("upscaler", "off") || FsrMissing() != null) settings["frame_generation"] = "off";

        online = new Online(UserFolder, () => Convert.ToString(settings["player_name"]));
        online.Changed += () => { if (refreshOnline != null) refreshOnline(); };
        AddTab("play", "\uE768", "Play", ShowPlay);
        AddTab("friends", "\uE716", "Friends", ShowFriends);
        AddTab("blobs", "\uE790", "My blobs", ShowBlobs);
        AddTab("graphics", "\uE7F4", "Graphics", ShowGraphics);
        AddTab("controls", "\uE7FC", "Controls", ShowControls);
        AddTab("game", "\uE713", "Game", ShowGame);
        Go(startPage);

        Find<Button>("PlayButton").Click += (s, e) => MainButton();
        window.PreviewMouseMove += (s, e) => { foreach (var b in Blobs(page)) b.Look(e.GetPosition(b)); };
        window.SourceInitialized += (s, e) => {
            var handle = new WindowInteropHelper(window).Handle; int dark = 1, color = 0x2B0E17;
            DwmSetWindowAttribute(handle, 20, ref dark, 4); DwmSetWindowAttribute(handle, 35, ref color, 4);
        };
        window.Closing += (s, e) => {
            if (online.Hosting && game != null && MessageBox.Show(window, "Friends can't find your lobby anymore if you close the launcher. Close it?", "REform", MessageBoxButton.YesNo) != MessageBoxResult.Yes) { e.Cancel = true; return; }
            if (installing) { e.Cancel = true; return; }
            if (unpacking != null) unpacking.Cancel(); if (updating != null) updating.Cancel();
            online.Dispose();
        };
        window.Activated += (s, e) => CheckFiles();
        CheckFiles(); FindGame();
        if (updated) Status("Updated to " + Updater.Name(Updater.Current) + "."); else if (undone) Status("The update was interrupted, the old version is back.");
        if (IsSetTo("check_updates", true)) LookForUpdate(false);
        TakePictures();
        new Application().Run(window);
    }
}
