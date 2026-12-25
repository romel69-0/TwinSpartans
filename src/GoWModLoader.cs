// God of War mod loader for the God of War Collection PC port: one window, a side for each game.
//
// Each game keeps its own folder beside this program (GoW1-ModLoader, GoW2-ModLoader) with its mods, settings, graphics
// files and log. A side shows the mods in its mods\ (each folder is a mod, loose files in mods\ are one more), on/off and
// load order, and a Play button. A mod's files can sit anywhere in its folder: a file is matched to the
// game file of the same name (all of the game's file names are unique), or to the same path
// (wad\r_perm.wad_ps3). Play writes the chosen files to active_mods.txt and starts gow1.exe or gow2.exe with
// gowc_modhook.dll, which shows the game those files in place of the ones in its archive.
// "GoW-ModLoader.exe --play 1" (or 2) starts that game straight away with what was ticked last time.
// The look is in loader\window.xaml and loader\page.xaml (built into the program). background.jpg in a game's folder is its
// picture; without it that side is plain.
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Media.Imaging;
using System.Windows.Shell;

static class Psarc
{
    static uint Be32(byte[] b, long o) { return (uint)(b[o] << 24 | b[o + 1] << 16 | b[o + 2] << 8 | b[o + 3]); }
    static long Be40(byte[] b, long o) { return (long)b[o] << 32 | Be32(b, o + 1); }

    // the archive's files and their sizes, from its TOC and manifest (entry 0)
    public static Dictionary<string, long> Members(string path)
    {
        using (var f = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read))
        {
            var hdr = new byte[32];
            f.Read(hdr, 0, 32);
            if (Encoding.ASCII.GetString(hdr, 0, 4) != "PSAR") throw new InvalidDataException("not a PSARC file");
            uint tocLen = Be32(hdr, 12), esz = Be32(hdr, 16), count = Be32(hdr, 20), bs = Be32(hdr, 24);
            var toc = new byte[tocLen - 32];
            f.Read(toc, 0, toc.Length);
            int width = bs <= 0x10000 ? 2 : bs <= 0x1000000 ? 3 : 4;
            long table = (long)esz * count;
            Func<long, uint> zsize = blk =>
            {
                uint z = 0;
                for (int w = 0; w < width; w++) z = z << 8 | toc[table + blk * width + w];
                return z == 0 ? bs : z;
            };
            // manifest: stored blocks (size == length) or zlib
            uint first = Be32(toc, 16);
            long size = Be40(toc, 20), pos = Be40(toc, 25);
            var manifest = new MemoryStream();
            for (long done = 0, b = first; done < size; b++)
            {
                uint z = zsize(b);
                long len = Math.Min(bs, size - done);
                var data = new byte[z];
                f.Position = pos;
                f.Read(data, 0, (int)z);
                pos += z;
                if (z == len) manifest.Write(data, 0, (int)z);
                else using (var d = new DeflateStream(new MemoryStream(data, 2, (int)z - 2), CompressionMode.Decompress)) d.CopyTo(manifest);
                done += len;
            }
            var names = Encoding.ASCII.GetString(manifest.ToArray()).Split('\n');
            var result = new Dictionary<string, long>();
            for (int i = 1; i < count && i - 1 < names.Length; i++)
                result[names[i - 1].TrimEnd('\r')] = Be40(toc, i * esz + 20);
            return result;
        }
    }
}

class Mod : INotifyPropertyChanged
{
    public string Name { get; set; }
    public string Dir;
    public bool On { get; set; }
    public bool Saved;                          // On as it is in modlist.txt
    public string Note { get; set; }            // the line under the name
    public bool Loose;                          // the loose files in mods\ itself
    public List<string[]> Files = new List<string[]>();   // {file, member or null}
    public Mod() { On = true; }
    public event PropertyChangedEventHandler PropertyChanged;
    public void Changed() { if (PropertyChanged != null) PropertyChanged(this, new PropertyChangedEventArgs(null)); }
}

static class Native
{
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct STARTUPINFO
    {
        public int cb; public string lpReserved, lpDesktop, lpTitle;
        public int dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
        public short wShowWindow, cbReserved2; public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct PROCESS_INFORMATION { public IntPtr hProcess, hThread; public int dwProcessId, dwThreadId; }

    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool CreateProcess(string app, StringBuilder cmd, IntPtr pa, IntPtr ta, bool inherit, uint flags,
                                     IntPtr env, string cwd, ref STARTUPINFO si, out PROCESS_INFORMATION pi);
    [DllImport("kernel32", SetLastError = true)]
    static extern IntPtr VirtualAllocEx(IntPtr p, IntPtr a, UIntPtr n, uint type, uint prot);
    [DllImport("kernel32", SetLastError = true)]
    static extern bool WriteProcessMemory(IntPtr p, IntPtr a, byte[] b, UIntPtr n, out UIntPtr w);
    [DllImport("kernel32", CharSet = CharSet.Unicode)]
    static extern IntPtr GetModuleHandle(string name);
    [DllImport("kernel32", CharSet = CharSet.Ansi)]
    static extern IntPtr GetProcAddress(IntPtr m, string name);
    [DllImport("kernel32", SetLastError = true)]
    static extern IntPtr CreateRemoteThread(IntPtr p, IntPtr sa, UIntPtr stack, IntPtr fn, IntPtr arg, uint flags, out uint id);
    [DllImport("kernel32")]
    static extern uint WaitForSingleObject(IntPtr h, uint ms);
    [DllImport("kernel32")]
    static extern bool GetExitCodeThread(IntPtr h, out uint code);
    [DllImport("kernel32")]
    static extern uint ResumeThread(IntPtr t);
    [DllImport("kernel32")]
    static extern bool TerminateProcess(IntPtr p, uint code);
    [DllImport("kernel32")]
    static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32")]
    static extern bool GetExitCodeProcess(IntPtr h, out uint code);

    // Starts exe suspended with no console, loads the dlls into it, each with a thread that calls LoadLibraryW (that
    // thread also runs the process start-up), waits for it, then lets the game's own thread run.
    // (An APC on the main thread crashed the game when this window app was the parent.)
    public static void StartWithDlls(string exe, string cwd, params string[] dlls)
    {
        const uint CREATE_SUSPENDED = 4, CREATE_NO_WINDOW = 0x08000000;
        var si = new STARTUPINFO { cb = Marshal.SizeOf(typeof(STARTUPINFO)) };
        PROCESS_INFORMATION pi;
        if (!CreateProcess(exe, new StringBuilder("\"" + exe + "\""), IntPtr.Zero, IntPtr.Zero, false,
                           CREATE_SUSPENDED | CREATE_NO_WINDOW, IntPtr.Zero, cwd, ref si, out pi))
            throw new Win32Exception();
        try
        {
            foreach (var dll in dlls)
            {
                var path = Encoding.Unicode.GetBytes(dll + "\0");
                IntPtr mem = VirtualAllocEx(pi.hProcess, IntPtr.Zero, (UIntPtr)path.Length, 0x3000, 4);
                UIntPtr w;
                uint tid, loaded = 0;
                IntPtr load = GetProcAddress(GetModuleHandle("kernel32.dll"), "LoadLibraryW");
                IntPtr th = mem == IntPtr.Zero || !WriteProcessMemory(pi.hProcess, mem, path, (UIntPtr)path.Length, out w)
                            ? IntPtr.Zero : CreateRemoteThread(pi.hProcess, IntPtr.Zero, UIntPtr.Zero, load, mem, 0, out tid);
                if (th != IntPtr.Zero)
                {
                    WaitForSingleObject(th, 15000);
                    GetExitCodeThread(th, out loaded);   // the low half of the DLL's address, 0 if it didn't load
                    CloseHandle(th);
                }
                if (loaded == 0)
                {
                    TerminateProcess(pi.hProcess, 1);
                    throw new Exception(Path.GetFileName(dll) + " didn't load into the game");
                }
            }
            ResumeThread(pi.hThread);
        }
        finally
        {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
}

// one game's side of the window
class GamePage
{
    readonly bool two;                          // God of War II
    readonly LoaderWindow window;
    readonly string home, Exe, Archive, ArchiveDir, AppName;
    readonly string[][] Costumes;
    // costume choice (second game): label, hero wad that replaces r_hero00/01/02 (null = the story costume)
    static readonly string[][] Costumes2 = {
        new[] { "Story (default)", null },
        new[] { "Cod of War", "r_hero10" },
        new[] { "Green scale armour", "r_hero11" },
        new[] { "Dark feathered", "r_hero12" },
        new[] { "Athena", "r_hero13" },
        new[] { "Hercules", "r_hero14" },
        new[] { "Un-ashed Kratos", "r_hero15" },
        new[] { "Heavy armour", "r_hero16" },
    };
    const string LooseName = "(loose files in mods)";
    string ModsDir { get { return Path.Combine(home, "mods"); } }
    string IniPath { get { return Path.Combine(home, AppName + ".ini"); } }
    string ListPath { get { return Path.Combine(ModsDir, "modlist.txt"); } }

    string port;                                // folder with gow1.exe
    Dictionary<string, long> members;           // the game's files, null if the archive can't be read
    Dictionary<string, string> byName;          // file name -> member
    string gameNote = "";
    List<Mod> mods = new List<Mod>();

    public readonly Grid View;
    public readonly int Game;
    readonly ListBox list; readonly StackPanel files; readonly TextBlock status, problem, port_; readonly ComboBox costume;
    CheckBox skipCutscenes, levelMenu, spawner, giveItem, coop, graphics, rtx, textures;
    readonly bool hasTextures;
    bool filling, autoPlay;
    Action afterAsk;

    public static string Folder(int game) { return Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "GoW" + game + "-ModLoader"); }
    T Get<T>(string name) { return (T)View.FindName(name); }

    public GamePage(int game, LoaderWindow w)
    {
        Game = game; window = w;
        two = game == 2;
        home = Folder(game);
        Exe = "gow" + game + ".exe"; Archive = "gow" + game + ".psarc"; ArchiveDir = @"PS3_GAME\USRDIR\GOW" + game + @"\exec";
        AppName = "GoW" + game + "-ModLoader";
        Costumes = two ? Costumes2 : new string[0][];
        hasTextures = Directory.Exists(Path.Combine(home, "textures")) && Directory.EnumerateFiles(Path.Combine(home, "textures"), "*.dds").Any();

        View = (Grid)LoaderWindow.Xaml("page.xaml");
        list = Get<ListBox>("List"); files = Get<StackPanel>("Files"); status = Get<TextBlock>("Status"); problem = Get<TextBlock>("Problem"); port_ = Get<TextBlock>("Port"); costume = Get<ComboBox>("Costume");
        Colours(two ? new[] { "#12161B", "#D3D6A0", "#14170F", "#EDF0EA", "#A3ABAA", "#1E242B", "#181D23", "#343D45", "#222932", "#E9D27C" }
                    : new[] { "#1B0F0B", "#D9512C", "#FFF6EE", "#F8EDE4", "#C2A496", "#2B1A14", "#23140F", "#4A3027", "#311E17", "#FFC08A" });
        Picture();

        Get<Button>("Play").Content = "Play " + (two ? "God of War II" : "God of War");
        Get<Button>("Play").Click += (s, e) => Play();
        Get<Button>("Change").Click += (s, e) => PickPort();
        Get<Button>("Up").Click += (s, e) => MoveMod(-1);
        Get<Button>("Down").Click += (s, e) => MoveMod(1);
        Get<Button>("OpenFolder").Click += (s, e) => { Directory.CreateDirectory(ModsDir); Process.Start("explorer.exe", "\"" + ModsDir + "\""); };
        Get<Button>("Refresh").Click += (s, e) => { LoadGame(); LoadMods(); };
        Get<Button>("AskOk").Click += (s, e) => { Get<Grid>("Ask").Visibility = Visibility.Collapsed; var next = afterAsk; afterAsk = null; if (next != null) next(); };
        View.PreviewKeyDown += (s, e) => { if (e.Key == Key.Escape && Get<Grid>("Ask").IsVisible) { afterAsk = null; Get<Grid>("Ask").Visibility = Visibility.Collapsed; e.Handled = true; } };
        RoutedEventHandler view = (s, e) =>
        {
            bool m = Get<RadioButton>("ShowMods").IsChecked == true;
            Get<Grid>("ModsView").Visibility = m ? Visibility.Visible : Visibility.Collapsed;
            Get<ScrollViewer>("OptionsView").Visibility = m ? Visibility.Collapsed : Visibility.Visible;
        };
        Get<RadioButton>("ShowMods").Checked += view; Get<RadioButton>("ShowOptions").Checked += view;
        Get<RadioButton>("Game" + game).IsChecked = true;
        var other = Get<RadioButton>("Game" + (3 - game));
        other.PreviewMouseLeftButtonDown += (s, e) => { e.Handled = true; window.Show(3 - Game); };      // each side keeps its own title lit
        other.Checked += (s, e) => { Get<RadioButton>("Game" + Game).IsChecked = true; window.Show(3 - Game); };
        if (!Directory.Exists(Folder(3 - game))) other.Visibility = Visibility.Collapsed;

        View.SizeChanged += (s, e) => Get<Border>("Details").Height = Math.Max(120, Math.Min(208, View.ActualHeight * .5 - 192));      // a low window keeps room for the list
        list.SelectionChanged += (s, e) => ShowDetails();
        RoutedEventHandler flip = (s, e) =>     // by mouse, key or screen reader; also comes when a row is first drawn: then nothing differs
        {
            var box = (CheckBox)e.OriginalSource; var m = (Mod)box.DataContext;
            m.On = box.IsChecked == true;
            if (m.On == m.Saved) return;
            list.SelectedItem = m;
            ModSwitched();
        };
        list.AddHandler(ToggleButton.CheckedEvent, flip); list.AddHandler(ToggleButton.UncheckedEvent, flip);
        list.PreviewKeyDown += (s, e) =>
        {
            var key = e.Key == Key.System ? e.SystemKey : e.Key;
            bool alt = (Keyboard.Modifiers & ModifierKeys.Alt) != 0;
            var m = list.SelectedItem as Mod;
            if (key == Key.Space && m != null) { m.On = !m.On; ModSwitched(); e.Handled = true; }
            if (alt && (key == Key.Up || key == Key.Down)) { MoveMod(key == Key.Up ? -1 : 1); e.Handled = true; }
        };

        port = ReadIni(IniPath, "port", home);
        skipCutscenes = Switch("skip_cutscenes", "Skip cutscenes", "Any face button ends a movie", "Scripts");
        levelMenu = Switch("level_menu", "Level select", "When paused: L3 + R3, or F8", "Scripts");
        spawner = Switch("spawner", "Enemy spawner", "When paused: L1 + R1, or F9", "Scripts");
        giveItem = Switch("items", "Give item", "When paused: L2 + R2, or F7", "Scripts");
        coop = Switch("coop", "Online co-op", "Experimental. In the game: F10", "Scripts", false);
        if (two) coop.Visibility = Visibility.Collapsed;
        graphics = Switch("graphics", "Modern graphics", "Light, shadows, reflections. F6 in the game turns it off and on");
        rtx = Switch("rtx", "Ray tracing (experimental)", "Real light from sun, moon, torches and fires. Needs an RTX card and Modern graphics");
        textures = Switch("textures", "HD textures", "Uses the pictures in the textures folder");
        if (!hasTextures) textures.Visibility = Visibility.Collapsed;
        rtx.Margin = new Thickness(54, 0, 0, 0);
        rtx.IsEnabled = graphics.IsChecked == true;
        graphics.Checked += (s, e) => rtx.IsEnabled = true; graphics.Unchecked += (s, e) => rtx.IsEnabled = false;
        if (Costumes.Length == 0) Get<Grid>("CostumeRow").Visibility = Visibility.Collapsed;
        foreach (var c in Costumes) costume.Items.Add(c[0]);
        if (Costumes.Length > 0) costume.SelectedIndex = Math.Max(0, Array.FindIndex(Costumes, c => c[1] != null && c[1] == IniValue(IniPath, "costume")));
        costume.SelectionChanged += (s, e) => SaveIni();
        // the game folder is the same for both games: found once, known to both
        if (port == null) port = ReadIni(Path.Combine(Folder(3 - game), "GoW" + (3 - game) + "-ModLoader.ini"), "port", Folder(3 - game));
    }

    void Colours(string[] c)
    {
        var names = new[] { "Bg", "Accent", "OnAccent", "Text", "Dim", "Panel", "Hover", "Track", "Pop", "Warn" };
        for (int i = 0; i < names.Length; i++) View.Resources[names[i]] = new SolidColorBrush((Color)ColorConverter.ConvertFromString(c[i]));
        var bg = (Color)ColorConverter.ConvertFromString(c[0]);
        Color accent = ((SolidColorBrush)Paint("Accent")).Color, panel = ((SolidColorBrush)Paint("Panel")).Color, text = ((SolidColorBrush)Paint("Text")).Color;
        View.Resources["GlowC"] = accent;
        View.Resources["Fade"] = new LinearGradientBrush(new GradientStopCollection { new GradientStop(bg, 0), new GradientStop(See(bg, 205), .12), new GradientStop(See(bg, 0), .34) }, 0);
        View.Resources["Metal"] = Down(two ? "#FFFFF4 #E4E6BE #8F9A78 #D9DDB4 #F6F7DC" : "#FFF6DC #F2C98C #B4632F #F0B878 #FFE9C4");
        View.Resources["Plate"] = Down(two ? "#F0F2C4 #C9CE92 #8E9660" : "#F2743F #CF4522 #8C2410");
        View.Resources["Rim"] = Down(two ? "#FFFFF0 #7D8456" : "#FFC79A #6E1D0C");
        View.Resources["Edge"] = new LinearGradientBrush(See(text, 70), See(accent, 28), 90);
        View.Resources["Glass"] = new SolidColorBrush(See(panel, 225));
        View.Resources["Sel"] = new LinearGradientBrush(new GradientStopCollection { new GradientStop(See(accent, 80), 0), new GradientStop(See(panel, 235), .55), new GradientStop(See(panel, 150), 1) }, 0);
        View.Resources["Foot"] = new LinearGradientBrush(Color.FromArgb(0, bg.R, bg.G, bg.B), Color.FromArgb(235, bg.R, bg.G, bg.B), 90);
        problem.Foreground = Paint("Warn");
    }
    static Color See(Color c, byte a) { return Color.FromArgb(a, c.R, c.G, c.B); }
    static Brush Down(string stops)             // colours from top to bottom
    {
        var c = stops.Split(' ');
        var b = new LinearGradientBrush { StartPoint = new Point(0, .08), EndPoint = new Point(0, .92) };
        for (int i = 0; i < c.Length; i++) b.GradientStops.Add(new GradientStop((Color)ColorConverter.ConvertFromString(c[i]), i / (c.Length - 1.0)));
        return b;
    }
    Brush Paint(string name) { return (Brush)View.Resources[name]; }

    static BitmapImage Load(string file)        // read at once, so the file stays free
    {
        try
        {
            var b = new BitmapImage();
            b.BeginInit(); b.CacheOption = BitmapCacheOption.OnLoad; b.CreateOptions = BitmapCreateOptions.IgnoreImageCache; b.UriSource = new Uri(file); b.EndInit();
            b.Freeze();
            return b;
        }
        catch (Exception) { return null; }      // missing or not a picture: go without
    }

    void Picture()
    {
        var b = Load(Path.Combine(home, "background.jpg"));
        var art = Get<Border>("Picture");
        if (SystemParameters.ClientAreaAnimation) Get<Border>("Fx").Child = new Effects(two, View);       // Windows' "Animation effects" switch
        if (b == null) return;
        RenderOptions.SetBitmapScalingMode(art, BitmapScalingMode.HighQuality);
        art.Background = new ImageBrush(b) { Stretch = Stretch.UniformToFill, AlignmentX = AlignmentX.Center, AlignmentY = AlignmentY.Top };
    }

    CheckBox Switch(string key, string title, string text, string place = "Switches", bool on = true)
    {
        var words = new StackPanel();
        words.Children.Add(new TextBlock { Text = title, FontFamily = (FontFamily)window.Font, FontSize = 19 });
        words.Children.Add(new TextBlock { Text = text, Style = (Style)View.Resources["Small"] });
        var box = new CheckBox { Content = words, IsChecked = (IniValue(IniPath, key) ?? (on ? "1" : "0")) != "0" };
        System.Windows.Automation.AutomationProperties.SetName(box, title);
        box.Margin = new Thickness(0);
        words.Margin = new Thickness(0, 7, 0, 7);
        box.Checked += (s, e) => { SaveIni(); ShowCount(); }; box.Unchecked += (s, e) => { SaveIni(); ShowCount(); };
        Get<Panel>(place).Children.Add(box);
        return box;
    }

    void Ask(string text, Action next)
    {
        Get<TextBlock>("AskText").Text = text;
        afterAsk = next;
        Get<Grid>("Ask").Visibility = Visibility.Visible;
        Get<Button>("AskOk").Focus();
    }

    bool open_;
    // this side is shown
    public void Open(bool playNow)
    {
        autoPlay = playNow;
        if (open_) { if (mods.Count > 0 || Directory.Exists(ModsDir)) RefreshIfChanged(); }
        else
        {
            open_ = true;
            if (port == null || !File.Exists(Path.Combine(port, Exe))) PickPort();
            else { LoadGame(); LoadMods(); }
            RefreshIfChanged();
        }
        if (playNow && port != null) Play();
    }

    // value of key= in an ini file, null if missing or empty
    static string IniValue(string file, string key)
    {
        if (!File.Exists(file)) return null;
        foreach (var raw in File.ReadAllLines(file))
        {
            var line = raw.Trim().TrimStart('﻿');
            if (!line.StartsWith(key + "=", StringComparison.OrdinalIgnoreCase)) continue;
            var v = line.Substring(key.Length + 1).Trim();
            return v.Length == 0 ? null : v;
        }
        return null;
    }

    // a path from an ini file; relative paths are taken from baseDir
    static string ReadIni(string file, string key, string baseDir)
    {
        var v = IniValue(file, key);
        return v == null ? null : Path.GetFullPath(Path.Combine(baseDir, v));
    }

    void SaveIni()
    {
        Func<string, CheckBox, string> line = (key, box) => key + "=" + (box.IsChecked == true ? "1" : "0") + "\r\n";
        File.WriteAllText(IniPath, (port != null ? "port=" + port + "\r\n" : "") + line("skip_cutscenes", skipCutscenes) + line("level_menu", levelMenu)
            + line("spawner", spawner) + line("items", giveItem) + line("coop", coop) + line("graphics", graphics) + line("rtx", rtx) + line("textures", textures)
            + (costume.SelectedIndex > 0 ? "costume=" + Costumes[costume.SelectedIndex][1] + "\r\n" : ""));
    }

    void PickPort()
    {
        var d = new Microsoft.Win32.OpenFileDialog { Title = "Find " + Exe + " in your God of War Collection PC folder", Filter = Exe + "|" + Exe, FileName = Exe };
        if (port != null && Directory.Exists(port)) d.InitialDirectory = port;
        if (d.ShowDialog(window) == true)
        {
            port = Path.GetDirectoryName(d.FileName);
            SaveIni();
        }
        LoadGame();
        LoadMods();
    }

    // the game's file list, from the copy named in the port's gowc.ini
    void LoadGame()
    {
        port_.Text = port ?? "Not chosen yet";
        members = null;
        byName = null;
        gameNote = "";
        if (port == null) { gameNote = "Choose the game folder first: Options, Change."; return; }
        string disc = ReadIni(Path.Combine(port, "gowc.ini"), "disc", port);
        string arc = disc == null ? null : Path.Combine(disc, ArchiveDir, Archive);
        if (disc != null && disc.EndsWith(".iso", StringComparison.OrdinalIgnoreCase))
            gameNote = "Your game copy is an .iso. Mods only work with a folder copy of the disc.";
        else if (arc == null || !File.Exists(arc))
            gameNote = "Can't find " + Archive + " (start the game once without mods so it remembers your game copy).";
        else
        {
            try
            {
                members = Psarc.Members(arc);
                byName = members.Keys.ToDictionary(k => k.Substring(k.LastIndexOf('/') + 1), k => k);
            }
            catch (Exception e) { gameNote = "Can't read " + Archive + ": " + e.Message; }
        }
    }

    // the mods in mods\, in the saved order (new ones at the end, on)
    void LoadMods()
    {
        Directory.CreateDirectory(ModsDir);
        var found = new Dictionary<string, Mod>(StringComparer.OrdinalIgnoreCase);
        foreach (var d in Directory.GetDirectories(ModsDir).OrderBy(x => x, StringComparer.OrdinalIgnoreCase))
            found[Path.GetFileName(d)] = new Mod { Name = Path.GetFileName(d), Dir = d };
        var loose = Directory.GetFiles(ModsDir).Where(f => !string.Equals(f, ListPath, StringComparison.OrdinalIgnoreCase)).ToList();
        if (loose.Count > 0) found[LooseName] = new Mod { Name = LooseName, Dir = ModsDir, Loose = true };

        mods.Clear();
        if (File.Exists(ListPath))
        {
            foreach (var raw in File.ReadAllLines(ListPath))
            {
                var line = raw.Trim();
                if (line.Length < 2 || (line[0] != '+' && line[0] != '-')) continue;
                Mod m;
                if (!found.TryGetValue(line.Substring(1), out m) || mods.Contains(m)) continue;
                m.On = line[0] == '+';
                mods.Add(m);
            }
        }
        foreach (var m in found.Values) if (!mods.Contains(m)) mods.Add(m);
        foreach (var m in mods) Scan(m);
        SaveList();
        Fill();
    }

    // a level of its own: up to nine characters, and its first record is called WAD_<file name> (modhook.c checks the same)
    static bool IsNewLevel(string f)
    {
        string name = Path.GetFileNameWithoutExtension(f);
        if (name.Length > 9 || !f.EndsWith(".wad_ps3", StringComparison.OrdinalIgnoreCase)) return false;
        var b = new byte[32];
        try { using (var s = File.OpenRead(f)) if (s.Read(b, 0, 32) != 32) return false; } catch (IOException) { return false; }
        return string.Equals(System.Text.Encoding.ASCII.GetString(b, 8, 24).Split('\0')[0], "WAD_" + name, StringComparison.OrdinalIgnoreCase);
    }

    // matches a mod's files to the game's files: same path, else same file name; a new level gets a place of its own
    void Scan(Mod m)
    {
        m.Files.Clear();
        var files = m.Loose ? Directory.GetFiles(m.Dir).Where(f => !string.Equals(f, ListPath, StringComparison.OrdinalIgnoreCase))
                            : Directory.GetFiles(m.Dir, "*", SearchOption.AllDirectories).AsEnumerable();
        foreach (var f in files.OrderBy(x => x, StringComparer.OrdinalIgnoreCase))
        {
            string member = null;
            if (members != null)
            {
                string rel = "/" + f.Substring(m.Dir.Length + 1).Replace('\\', '/').ToLowerInvariant();
                if (members.ContainsKey(rel)) member = rel;
                else if (!byName.TryGetValue(Path.GetFileName(f).ToLowerInvariant(), out member) && Archive == "gow1.psarc" && IsNewLevel(f))
                    member = "/wad/" + Path.GetFileName(f).ToLowerInvariant();
            }
            m.Files.Add(new[] { f, member });
        }
    }

    void Fill()
    {
        filling = true;
        int sel = list.SelectedIndex;
        list.ItemsSource = null;
        list.ItemsSource = mods;
        if (mods.Count > 0) list.SelectedIndex = Math.Max(0, Math.Min(sel, mods.Count - 1));
        Get<StackPanel>("Empty").Visibility = mods.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        Get<Border>("Details").Visibility = mods.Count == 0 ? Visibility.Collapsed : Visibility.Visible;
        filling = false;
        ShowAll();
    }

    void ModSwitched() { SaveList(); ShowAll(); }

    void SaveList()
    {
        File.WriteAllLines(ListPath, mods.Select(m => (m.On ? "+" : "-") + m.Name));
        foreach (var m in mods) m.Saved = m.On;
    }

    // member -> the mod file that the game gets (later mods win)
    Dictionary<string, string[]> Active()
    {
        var pick = new Dictionary<string, string[]>();
        foreach (var m in mods.Where(x => x.On))
            foreach (var f in m.Files.Where(x => x[1] != null)) pick[f[1]] = new[] { f[0], m.Name };
        return pick;
    }

    static string Count(int n, string one) { return n + " " + one + (n == 1 ? "" : "s"); }

    // the line under each mod, the summary over the Play button, and the chosen mod's details
    void ShowAll()
    {
        var active = Active();
        foreach (var m in mods)
        {
            var good = m.Files.Where(f => f[1] != null).ToList();
            int levels = members == null ? 0 : good.Count(f => !members.ContainsKey(f[1]));
            var lost = m.On ? good.Where(f => active[f[1]][1] != m.Name).Select(f => active[f[1]][1]).ToList() : new List<string>();
            m.Note = members == null ? Count(m.Files.Count, "file")
                   : good.Count == 0 ? "No game files in it"
                   : (levels > 0 ? Count(levels, "new level") : "") + (levels > 0 && good.Count > levels ? ", " : "") + (good.Count > levels ? "changes " + Count(good.Count - levels, "game file") : "");
            m.Note = char.ToUpperInvariant(m.Note[0]) + m.Note.Substring(1);
            if (lost.Count > 0) m.Note += ". " + string.Join(" and ", lost.Distinct()) + " wins on " + (lost.Count == good.Count ? "all of them" : lost.Count.ToString());
            m.Changed();
        }
        ShowCount();
        problem.Text = gameNote;
        problem.Visibility = gameNote.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        ShowDetails();
    }

    // the line over the Play button
    void ShowCount()
    {
        int by = Active().Values.Select(v => v[1]).Distinct().Count(), scripts = Get<Panel>("Scripts").Children.Cast<CheckBox>().Count(b => b.IsChecked == true);
        status.Text = by + scripts == 0 ? "No mods on" : string.Join(" and ", new[] { by > 0 ? Count(by, "mod") : null, scripts > 0 ? Count(scripts, "script") : null }.Where(x => x != null)) + " on";
    }

    void ShowDetails()
    {
        if (filling) return;
        var m = list.SelectedItem as Mod;
        files.Children.Clear();
        Get<ScrollViewer>("FilesScroll").ScrollToTop();
        if (m == null) return;
        int i = list.SelectedIndex;
        Get<Button>("Up").IsEnabled = i > 0; Get<Button>("Down").IsEnabled = i < mods.Count - 1;
        Get<TextBlock>("DetailName").Text = m.Name;
        var pic = m.Loose ? null : Load(Path.Combine(m.Dir, "preview.png"));
        var box = Get<Border>("PreviewBox");
        box.Visibility = pic == null ? Visibility.Collapsed : Visibility.Visible;
        box.Background = pic == null ? null : new ImageBrush(pic) { Stretch = Stretch.UniformToFill, Viewbox = pic.PixelWidth > 2 * pic.PixelHeight ? new Rect(.75, 0, .25, 1) : new Rect(0, 0, 1, 1) };   // a very wide picture is a row of views: show the last one
        var active = Active();
        if (m.Files.Count == 0) Line("This folder has no files.", "");
        foreach (var f in m.Files.OrderBy(x => x[1] == null))
        {
            string shown = f[0].Substring(m.Dir.Length + 1), text;
            var info = new FileInfo(f[0]);
            if (!info.Exists) continue;
            string mb = string.Format("{0:0.0} MB", info.Length / 1048576.0);
            if (f[1] == null) text = members == null ? mb : "Not a game file, ignored";
            else if (members.ContainsKey(f[1])) text = "Replaces the game's file, " + mb + string.Format(" instead of {0:0.0} MB", members[f[1]] / 1048576.0);
            else text = "New level, " + mb + ". Pause the game, press F8: it is at the top of the list";
            string[] winner;
            if (m.On && f[1] != null && active.TryGetValue(f[1], out winner) && winner[1] != m.Name) text = winner[1] + " changes it too and wins";
            Line(shown, text);
        }
    }

    void Line(string name, string text)
    {
        files.Children.Add(new TextBlock { Text = name, TextTrimming = TextTrimming.CharacterEllipsis, FontSize = 13.5 });
        if (text.Length > 0) files.Children.Add(new TextBlock { Text = text, Style = (Style)View.Resources["Small"], Margin = new Thickness(0, 0, 0, 7) });
    }

    void MoveMod(int by)
    {
        int i = list.SelectedIndex, j = i + by;
        if (i < 0 || j < 0 || j >= mods.Count) return;
        var m = mods[i];
        mods.RemoveAt(i);
        mods.Insert(j, m);
        Fill();
        list.SelectedIndex = j;
        list.ScrollIntoView(m);
        list.UpdateLayout();
        var row = (ListBoxItem)list.ItemContainerGenerator.ContainerFromItem(m);
        if (row != null && !Get<Button>("Up").IsKeyboardFocused && !Get<Button>("Down").IsKeyboardFocused) row.Focus();
        SaveList();
    }

    // files added or removed while the window was in the background
    string lastLook;
    void RefreshIfChanged()
    {
        if (!Directory.Exists(ModsDir)) return;
        var look = string.Join("|", Directory.GetFiles(ModsDir, "*", SearchOption.AllDirectories).Where(f => f != ListPath)
            .Select(f => f + ":" + File.GetLastWriteTimeUtc(f).Ticks));
        if (lastLook != null && look != lastLook) LoadMods();
        lastLook = look;
    }

    void Play()
    {
        if (port == null) { PickPort(); return; }
        var running = new[] { "gow1", "gow2", "gamesel" }.SelectMany(Process.GetProcessesByName).FirstOrDefault();
        if (running != null) { Ask(running.ProcessName + ".exe is already running. Close the game first: mods load when it starts.", null); return; }
        if (!File.Exists(Path.Combine(home, "gowc_modhook.dll"))) { Ask("gowc_modhook.dll is missing in the folder " + AppName + ".", null); return; }
        if (!two && coop.IsChecked == true && !File.Exists(Path.Combine(home, "gowc_coop.dll"))) { Ask("gowc_coop.dll is missing in the folder " + AppName + ". Turn Online co-op off or put the file back.", null); return; }
        string upscaler = IniValue(Path.Combine(port, "settings.ini"), "Upscaler");
        if (graphics.IsChecked == true && !autoPlay && (upscaler == null || upscaler.Equals("Off", StringComparison.OrdinalIgnoreCase)))
            Ask("Modern graphics needs the port's upscaler. In the game press F1 and set Upscaler to FSR.", Start);
        else Start();
    }

    void Start()
    {
        foreach (var m in mods) Scan(m);   // files may have changed since the window opened
        var lines = Active().Select(kv => Archive + "\t" + kv.Key + "\t" + kv.Value[0]).ToList();
        if (costume.SelectedIndex > 0)   // after the mods, so the costume wins over a mod that replaces the hero; '@' = a member of the same archive
            foreach (var hero in new[] { "r_hero00", "r_hero01", "r_hero02" })
                lines.Add(Archive + "\t/wad/" + hero + ".wad_ps3\t@/wad/" + Costumes[costume.SelectedIndex][1] + ".wad_ps3");
        if (skipCutscenes.IsChecked == true) lines.Add("skip_movies");   // options for the DLL (lines without tabs)
        if (levelMenu.IsChecked == true) lines.Add("level_menu");
        if (spawner.IsChecked == true) lines.Add("spawner");
        if (giveItem.IsChecked == true) lines.Add("items");
        if (graphics.IsChecked == true) lines.Add("graphics");
        if (graphics.IsChecked == true && rtx.IsChecked == true) lines.Add("rtx");
        if (hasTextures && textures.IsChecked == true) lines.Add("textures");
        File.WriteAllLines(Path.Combine(home, "active_mods.txt"), lines, new UTF8Encoding(false));
        try { File.Delete(Path.Combine(home, "modloader.log")); } catch { }
        var dlls = new List<string> { Path.Combine(home, "gowc_modhook.dll") };
        if (!two && coop.IsChecked == true) dlls.Add(Path.Combine(home, "gowc_coop.dll"));
        try { Native.StartWithDlls(Path.Combine(port, Exe), port, dlls.ToArray()); }
        catch (Exception e) { Ask("Can't start the game: " + e.Message, null); return; }
        window.Close();
    }
}

// What moves: fire and embers (first game) or storm and lightning (second), the picture following the mouse, the Play button's glow.
class Effects : FrameworkElement
{
    struct Mote { public double X, Y, Vx, Vy, Size, Phase, Age, Life; public bool Hot; }
    const int Steps = 12;                       // glows ready-made as pictures for this many strengths: far cheaper to draw than gradients
    readonly bool storm; readonly Grid view; readonly Border picture; readonly Button play;
    readonly ScaleTransform zoom = new ScaleTransform(1.07, 1.07); readonly TranslateTransform move = new TranslateTransform(), slide = new TranslateTransform();
    readonly Random rnd = new Random();
    readonly Mote[] motes;
    readonly ImageSource[] hot, cold, core, mist, flash; readonly Pen[][] bolt;
    Geometry strike; Point strikeAt; double strikeAge = 99, next = 1.1, now, last = -1;
    Window window;

    public Effects(bool storm, Grid view)
    {
        this.storm = storm; this.view = view;
        picture = (Border)view.FindName("Picture"); play = (Button)view.FindName("Play");
        picture.RenderTransform = new TransformGroup { Children = { zoom, move } };
        motes = new Mote[storm ? 80 : 110];
        hot = Glow("#FFB45A", "#FF5A1E", .85); cold = Glow("#D8F2E4", "#6FC9B4", .5); core = Glow("#FFF6D8", "#FFC46A", 1);
        mist = storm ? Glow("#5F7F7A", "#24363A", .30) : Glow("#C8623A", "#5A2414", .34);
        flash = Glow("#D9FFF2", "#5FB8A8", .55);
        bolt = new[] { Pens("#3FA08E", 15, .16), Pens("#8FE8D2", 5, .42), Pens("#F4FFFA", 1.7, 1) };
        Loaded += (s, e) => { window = Window.GetWindow(this); last = -1; CompositionTarget.Rendering += Tick; Enter(); };
        Unloaded += (s, e) => CompositionTarget.Rendering -= Tick;
    }

    static Color C(string s, double a) { var c = (Color)ColorConverter.ConvertFromString(s); c.A = (byte)(255 * a); return c; }
    static ImageSource[] Glow(string inner, string outer, double strength)
    {
        return Enumerable.Range(1, Steps).Select(i =>
        {
            double a = strength * i / Steps;
            var b = new RadialGradientBrush { GradientStops = { new GradientStop(C(inner, a), 0), new GradientStop(C(outer, a * .42), .28), new GradientStop(C(outer, a * .12), .6), new GradientStop(C(outer, 0), 1) } };
            var v = new DrawingVisual();
            using (var c = v.RenderOpen()) c.DrawEllipse(b, null, new Point(64, 64), 64, 64);
            var pic = new RenderTargetBitmap(128, 128, 96, 96, PixelFormats.Pbgra32);
            pic.Render(v); pic.Freeze();
            return (ImageSource)pic;
        }).ToArray();
    }
    static Pen[] Pens(string colour, double width, double strength)
    {
        return Enumerable.Range(1, Steps).Select(i =>
        {
            var p = new Pen(new SolidColorBrush(C(colour, strength * i / Steps)), width) { LineJoin = PenLineJoin.Round, StartLineCap = PenLineCap.Round, EndLineCap = PenLineCap.Triangle };
            p.Freeze();
            return p;
        }).ToArray();
    }
    static T At<T>(T[] ready, double strength) where T : class { int i = (int)(strength * Steps) - 1; return i < 0 ? null : ready[Math.Min(i, Steps - 1)]; }
    static void Put(DrawingContext c, ImageSource glow, Point at, double rx, double ry) { if (glow != null) c.DrawImage(glow, new Rect(at.X - rx, at.Y - ry, rx * 2, ry * 2)); }
    double R(double a, double b) { return a + rnd.NextDouble() * (b - a); }

    // the two sides slide in when a game is shown
    void Enter()
    {
        foreach (var n in new[] { "Left", "Right" })
        {
            var e = (FrameworkElement)view.FindName(n);
            var t = new TranslateTransform(); e.RenderTransform = t;
            t.BeginAnimation(n == "Left" ? TranslateTransform.XProperty : TranslateTransform.YProperty, new DoubleAnimation(n == "Left" ? -26 : 26, 0, TimeSpan.FromMilliseconds(520)) { EasingFunction = new CubicEase() });
        }
    }

    void Born(ref Mote m, bool anywhere)
    {
        double w = ActualWidth, h = ActualHeight;
        bool big = rnd.NextDouble() < .1;       // near the eye: large and faint
        m.Hot = !storm || rnd.NextDouble() < .3;
        m.Size = big ? R(5, 9) : R(.9, 2.6);
        m.X = rnd.NextDouble() < .8 ? R(w * .5, w * 1.02) : R(0, w * .5);
        m.Y = anywhere ? R(0, h) : storm ? R(-.05 * h, h) : h + 12;
        m.Vx = storm ? -R(40, 130) : R(-9, 9); m.Vy = storm ? R(-26, 22) : -R(26, 95);
        if (big) { m.Vx *= 1.6; m.Vy *= 1.5; }
        m.Phase = R(0, 6.28); m.Life = storm ? R(3, 8) : R(5, 13); m.Age = anywhere ? R(0, m.Life) : 0;
        if (storm && !anywhere && rnd.NextDouble() < .5) m.X = w + 10;
    }

    void Tick(object sender, EventArgs e)
    {
        double t = ((RenderingEventArgs)e).RenderingTime.TotalSeconds;
        if (last < 0) { last = t; if (motes[0].Life == 0 && ActualWidth > 0) for (int i = 0; i < motes.Length; i++) Born(ref motes[i], true); return; }
        double dt = t - last;
        if (dt < (window.IsActive ? .022 : .09) || window.WindowState == WindowState.Minimized) return;      // slower in the background
        last = t; dt = Math.Min(dt, .1); now += dt;

        for (int i = 0; i < motes.Length; i++)
        {
            var m = motes[i];
            m.Age += dt;
            m.X += (m.Vx + Math.Sin(now * 1.7 + m.Phase) * (storm ? 14 : 20)) * dt;
            m.Y += (m.Vy + (storm ? Math.Sin(now * 1.3 + m.Phase) * 24 : 0)) * dt;
            if (m.Age > m.Life || m.Y < -20 || m.X < -30) Born(ref m, false);
            motes[i] = m;
        }
        strikeAge += dt;
        if (storm && (next -= dt) < 0 && ActualWidth > 0) { Strike(); next = R(5, 11); }

        // the picture leans a little against the mouse, and breathes
        var p = Mouse.GetPosition(view);
        double px = view.ActualWidth > 0 ? Math.Max(-1, Math.Min(1, p.X / view.ActualWidth * 2 - 1)) : 0, py = view.ActualHeight > 0 ? Math.Max(-1, Math.Min(1, p.Y / view.ActualHeight * 2 - 1)) : 0;
        double ease = 1 - Math.Exp(-dt * 3);
        move.X += (-px * 11 - move.X) * ease; move.Y += (-py * 8 - move.Y) * ease;
        zoom.ScaleX = zoom.ScaleY = 1.07 + .012 * Math.Sin(now * .32);

        var glow = play.Template.FindName("glow", play) as Border; var sheen = play.Template.FindName("sheen", play) as FrameworkElement;
        if (glow != null) glow.Opacity = play.IsMouseOver ? .95 : .5 + .16 * Math.Sin(now * 1.9) + (storm ? 0 : .05 * Math.Sin(now * 11));
        if (sheen != null)
        {
            double k = now % 5.5 / 1.1;         // once every 5.5 s
            sheen.Opacity = k < 1 ? .75 : 0;
            if (sheen.RenderTransform.IsFrozen) sheen.RenderTransform = new TransformGroup { Children = { new SkewTransform(-24, 0), slide } };       // a template's own is locked
            slide.X = -120 + k * (play.ActualWidth + 260);
        }
        InvalidateVisual();
    }

    // a jagged line from the clouds, with branches
    void Strike()
    {
        double w = ActualWidth, h = ActualHeight;
        var a = new Point(R(w * .84, w * .985), -10); var b = new Point(a.X + R(-.03, .05) * w, h * R(.36, .62));
        var g = new StreamGeometry();
        using (var c = g.Open())
        {
            var main = Jagged(a, b, 6, .16);
            c.BeginFigure(main[0], false, false); c.PolyLineTo(main.Skip(1).ToArray(), true, true);
            for (int i = 0; i < 4; i++)
            {
                var s = main[rnd.Next(8, main.Count - 12)]; double l = h * R(.07, .2);
                var branch = Jagged(s, new Point(s.X + (rnd.Next(2) * 2 - 1) * l * R(.5, 1), s.Y + l), 4, .2);
                c.BeginFigure(s, false, false); c.PolyLineTo(branch.Skip(1).ToArray(), true, true);
            }
        }
        g.Freeze();
        strike = g; strikeAt = a; strikeAge = 0;
    }
    List<Point> Jagged(Point a, Point b, int depth, double rough)
    {
        var l = new List<Point> { a, b };
        for (double d = (b - a).Length * rough; depth-- > 0; d *= .54)
            for (int i = l.Count - 1; i > 0; i--)
            {
                var v = l[i] - l[i - 1]; var n = new Vector(-v.Y, v.X); n.Normalize();
                l.Insert(i, l[i - 1] + v / 2 + n * R(-d, d));
            }
        return l;
    }

    protected override void OnRender(DrawingContext c)
    {
        double w = ActualWidth, h = ActualHeight;
        if (w < 1 || motes[0].Life == 0) return;
        for (int i = 0; i < 4; i++)             // smoke or mist, low in the picture
        {
            double x = w * (.55 + .16 * i) + Math.Sin(now * .13 + i * 2.1) * w * .07, y = h * (.97 - .05 * (i % 2));
            Put(c, At(mist, .62 + .3 * Math.Sin(now * .4 + i * 1.7)), new Point(x, y), w * .24, h * .24);
        }
        if (!storm)                             // firelight from below; three slow waves together look like a flame
            Put(c, At(hot, .20 + .07 * Math.Sin(now * 2.3) + .05 * Math.Sin(now * 5.1 + 1) + .03 * Math.Sin(now * 9.7)), new Point(w * .80, h * 1.05), w * .36, h * .42);
        else if (strikeAge < 1.4)
        {
            double s = Math.Exp(-strikeAge * 7) + (strikeAge > .16 ? .6 * Math.Exp(-(strikeAge - .16) * 4.5) : 0);     // one flash and one echo
            var f = At(flash, s * .7);
            Put(c, f, strikeAt, w * .55, h * .95);
            foreach (var pens in bolt) { var pen = At(pens, s); if (pen != null) c.DrawGeometry(null, pen, strike); }
        }
        foreach (var m in motes)
        {
            double life = m.Age / m.Life, a = Math.Min(1, life * 6) * Math.Min(1, (1 - life) * 2.5) * (.72 + .28 * Math.Sin(now * 7 + m.Phase * 3));
            if (m.X < w * .5) a *= .5;          // quieter behind the words
            var p = new Point(m.X, m.Y);
            if (m.Size > 4) { var b = At(m.Hot ? hot : cold, a * .3); Put(c, b, p, m.Size * 3, m.Size * 3); continue; }
            var halo = At(m.Hot ? hot : cold, a * (m.Hot ? .8 : .5)); var dot = At(m.Hot ? core : cold, a);
            Put(c, halo, p, m.Size * 5, m.Size * 5);
            Put(c, dot, p, m.Size * 1.5, m.Size * 1.5);
        }
    }
}

class LoaderWindow
{
    readonly Window w;
    public object Font { get { return w.Resources["Title"]; } }
    readonly List<GamePage> pages = new List<GamePage>();
    readonly string last = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "GoW-ModLoader.ini");       // the game shown last
    readonly Grid all;
    GamePage now;

    public static object Xaml(string name)
    {
        using (var s = Assembly.GetExecutingAssembly().GetManifestResourceStream(name)) return XamlReader.Load(s);
    }
    public static implicit operator Window(LoaderWindow l) { return l.w; }
    public void Close() { w.Close(); }

    LoaderWindow(int playGame)
    {
        w = (Window)Xaml("window.xaml");
        // the titles' letters: GoW-ModLoader-2.ttf (War Title, not for releases) if it is there, else GoW-ModLoader.ttf (Ash Blade, ours)
        string here = AppDomain.CurrentDomain.BaseDirectory;
        w.Resources["Title"] = new FontFamily(new Uri(here), (File.Exists(here + "GoW-ModLoader-2.ttf") ? "./#War Title" : "./#Ash Blade") + ", Palatino Linotype, Georgia");
        try { using (var i = System.Drawing.Icon.ExtractAssociatedIcon(Assembly.GetExecutingAssembly().Location)) w.Icon = Imaging.CreateBitmapSourceFromHIcon(i.Handle, Int32Rect.Empty, BitmapSizeOptions.FromEmptyOptions()); } catch { }
        w.Width = Math.Min(w.Width, SystemParameters.WorkArea.Width); w.Height = Math.Min(w.Height, SystemParameters.WorkArea.Height);
        ((Button)w.FindName("Min")).Click += (s, e) => w.WindowState = WindowState.Minimized;
        ((Button)w.FindName("Max")).Click += (s, e) => w.WindowState = w.WindowState == WindowState.Maximized ? WindowState.Normal : WindowState.Maximized;
        ((Button)w.FindName("Close")).Click += (s, e) => w.Close();
        w.StateChanged += (s, e) =>
        {
            bool full = w.WindowState == WindowState.Maximized;
            ((Grid)w.FindName("Root")).Margin = new Thickness(full ? 7 : 0);     // a borderless window reaches past the screen when maximised
            ((Button)w.FindName("Max")).Content = full ? "\uE923" : "\uE922";
        };
        foreach (int g in new[] { 1, 2 }) if (Directory.Exists(GamePage.Folder(g))) pages.Add(new GamePage(g, this));
        int want = playGame > 0 ? playGame : File.Exists(last) && File.ReadAllText(last).Contains("game=2") ? 2 : 1;
        now = pages.FirstOrDefault(p => p.Game == want) ?? pages.FirstOrDefault();
        all = (Grid)w.FindName("Pages");
        if (now != null) all.Children.Add(now.View);        // only the side in view is in the window, so keys and screen readers can't reach the other
        w.ContentRendered += (s, e) =>
        {
            if (now == null)
            {
                MessageBox.Show(w, "The folders GoW1-ModLoader and GoW2-ModLoader are missing. Keep them beside this program.", w.Title, MessageBoxButton.OK, MessageBoxImage.Error);
                w.Close();
                return;
            }
            now.Open(now.Game == playGame);
            w.Activated += (s2, e2) => now.Open(false);
        };
    }

    public void Show(int game)
    {
        var next = pages.FirstOrDefault(p => p.Game == game);
        if (next == null || next == now) return;
        var old = now;
        now = next;
        all.Children.Remove(next.View);     // still there when switched back during the fade
        all.Children.Add(next.View);
        if (SystemParameters.ClientAreaAnimation)
        {
            var fade = new DoubleAnimation(0, 1, TimeSpan.FromMilliseconds(320)) { EasingFunction = new QuadraticEase() };
            fade.Completed += (s, e) => { if (now == next) all.Children.Remove(old.View); };
            next.View.BeginAnimation(UIElement.OpacityProperty, fade);
        }
        else all.Children.Remove(old.View);
        ((RadioButton)next.View.FindName("Game" + game)).Focus();
        next.Open(false);
        try { File.WriteAllText(last, "game=" + game + "\r\n"); } catch { }
    }

    [STAThread]
    static void Main(string[] args)
    {
        int i = Array.FindIndex(args, a => a.Equals("--play", StringComparison.OrdinalIgnoreCase));
        int game = i < 0 ? 0 : i + 1 < args.Length && args[i + 1] == "2" ? 2 : 1;
        new Application().Run(new LoaderWindow(game));
    }
}
