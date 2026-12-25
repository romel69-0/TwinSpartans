// The GoW1 mod engine's window: starts the port with the engine in it, or puts the engine into a game that already
// runs (also one the mod loader started). Shows the mods (ticks) and what they write, and runs one-line commands.
using System;
using System.ComponentModel;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows.Forms;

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

    public static bool Inject(IntPtr process, string dll)
    {
        var path = Encoding.Unicode.GetBytes(dll + "\0");
        IntPtr mem = VirtualAllocEx(process, IntPtr.Zero, (UIntPtr)path.Length, 0x3000, 4);
        UIntPtr w;
        uint tid, loaded = 0;
        if (mem == IntPtr.Zero || !WriteProcessMemory(process, mem, path, (UIntPtr)path.Length, out w)) return false;
        IntPtr th = CreateRemoteThread(process, IntPtr.Zero, UIntPtr.Zero, GetProcAddress(GetModuleHandle("kernel32.dll"), "LoadLibraryW"), mem, 0, out tid);
        if (th == IntPtr.Zero) return false;
        WaitForSingleObject(th, 15000);
        GetExitCodeThread(th, out loaded);
        CloseHandle(th);
        return loaded != 0;
    }
    public static void StartWithDll(string exe, string cwd, string dll)
    {
        const uint CREATE_SUSPENDED = 4, CREATE_NO_WINDOW = 0x08000000;
        var si = new STARTUPINFO { cb = Marshal.SizeOf(typeof(STARTUPINFO)) };
        PROCESS_INFORMATION pi;
        if (!CreateProcess(exe, new StringBuilder("\"" + exe + "\""), IntPtr.Zero, IntPtr.Zero, false,
                           CREATE_SUSPENDED | CREATE_NO_WINDOW, IntPtr.Zero, cwd, ref si, out pi)) throw new Win32Exception();
        try
        {
            if (!Inject(pi.hProcess, dll)) { TerminateProcess(pi.hProcess, 1); throw new Exception("the engine didn't load into the game"); }
            ResumeThread(pi.hThread);
        }
        finally { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    }
}

class EngineForm : Form
{
    const AnchorStyles Low = AnchorStyles.Bottom | AnchorStyles.Left;
    static readonly string home = AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\');
    readonly Button play = new Button { Text = "Start game", Bounds = new Rectangle(12, 12, 150, 34) };
    readonly Button open = new Button { Text = "Mods folder", Bounds = new Rectangle(12, 400, 92, 28), Anchor = Low };
    readonly Button make = new Button { Text = "New mod", Bounds = new Rectangle(110, 400, 92, 28), Anchor = Low };
    readonly Button guide = new Button { Text = "Guide", Bounds = new Rectangle(208, 400, 60, 28), Anchor = Low };
    readonly Label status = new Label { Bounds = new Rectangle(172, 20, 616, 20), AutoEllipsis = true, Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right };
    readonly CheckedListBox list = new CheckedListBox { Bounds = new Rectangle(12, 56, 256, 336), IntegralHeight = false, Anchor = AnchorStyles.Top | Low };
    readonly TextBox log = new TextBox { Bounds = new Rectangle(280, 56, 508, 336), Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Both, WordWrap = false, Font = new Font("Consolas", 9), BackColor = Color.White, Anchor = AnchorStyles.Top | Low | AnchorStyles.Right };
    readonly Label ask = new Label { Text = "Command:", Bounds = new Rectangle(280, 407, 62, 20), Anchor = Low };
    readonly TextBox command = new TextBox { Bounds = new Rectangle(344, 403, 444, 24), Font = new Font("Consolas", 9), Anchor = Low | AnchorStyles.Right };
    readonly Timer timer = new Timer { Interval = 500 };
    string port, seenLog = "", seenMods = null;
    bool filling;

    static string At(string f) { return Path.Combine(home, f); }
    static Process Game() { return Process.GetProcessesByName("gow1").FirstOrDefault(); }
    static bool HasEngine(Process p)
    {
        try { return p.Modules.Cast<ProcessModule>().Any(m => m.ModuleName.Equals("gowc_engine.dll", StringComparison.OrdinalIgnoreCase)); }
        catch (Exception) { return false; }                  // (it is just starting or ending)
    }

    public EngineForm()
    {
        Text = "GoW1 Mod Engine";
        ClientSize = new Size(800, 440);
        MinimumSize = new Size(640, 360);
        StartPosition = FormStartPosition.CenterScreen;
        Controls.AddRange(new Control[] { play, status, list, log, open, make, guide, ask, command });
        Directory.CreateDirectory(At("mods"));
        port = Read("port.txt").Trim();
        play.Click += (s, e) => Play();
        open.Click += (s, e) => Process.Start("explorer.exe", "\"" + At("mods") + "\"");
        guide.Click += (s, e) => Process.Start("notepad.exe", "\"" + At("GUIDE.md") + "\"");
        make.Click += (s, e) => NewMod();
        list.ItemCheck += (s, e) =>
        {
            if (filling) return;
            string name = (string)list.Items[e.Index];
            var off = Read("off.txt").Split('\n').Select(x => x.Trim()).Where(x => x != "" && x != name).ToList();
            if (e.NewValue != CheckState.Checked) off.Add(name);
            File.WriteAllText(At("off.txt"), string.Join("\n", off) + "\n");
        };
        list.DoubleClick += (s, e) =>
        {
            if (list.SelectedItem == null) return;
            string f = At("mods\\" + list.SelectedItem + ".js");
            Process.Start("notepad.exe", "\"" + (File.Exists(f) ? f : At("mods\\" + list.SelectedItem + "\\main.js")) + "\"");
        };
        command.KeyDown += (s, e) =>
        {
            if (e.KeyCode != Keys.Enter || command.Text.Trim() == "") return;
            e.SuppressKeyPress = true;
            File.WriteAllText(At("command.new"), command.Text);
            File.Delete(At("command.js"));
            File.Move(At("command.new"), At("command.js"));
            command.SelectAll();
        };
        timer.Tick += (s, e) => Look();
        timer.Start();
        Look();
    }

    static string Read(string f)
    {
        try
        {
            using (var s = new FileStream(At(f), FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
            using (var r = new StreamReader(s)) return r.ReadToEnd();
        }
        catch (IOException) { return ""; }
    }

    void Look()
    {
        var p = Game();
        bool has = p != null && HasEngine(p);
        play.Enabled = !has;
        play.Text = p == null || has ? "Start game" : "Add to running game";
        status.Text = has ? "Running. F4 in the game opens the mods. A mod starts again when its file is saved."
                    : p != null ? "The game runs without the engine." : "The game is not running.";
        string text = Read("engine.log");
        if (text != seenLog)
        {
            seenLog = text;
            log.Text = (text.Length > 60000 ? text.Substring(text.Length - 60000) : text).Replace("\r", "").Replace("\n", "\r\n");
            log.SelectionStart = log.TextLength;
            log.ScrollToCaret();
        }
        var names = Directory.GetFiles(At("mods"), "*.js").Select(Path.GetFileNameWithoutExtension)
            .Concat(Directory.GetDirectories(At("mods")).Where(d => File.Exists(Path.Combine(d, "main.js"))).Select(Path.GetFileName)).OrderBy(n => n).ToArray();
        var off = Read("off.txt").Split('\n').Select(x => x.Trim()).ToArray();
        string now = string.Join("|", names) + "||" + string.Join("|", off);
        if (now == seenMods) return;
        seenMods = now;
        filling = true;
        list.Items.Clear();
        foreach (var n in names) list.Items.Add(n, !off.Contains(n));
        filling = false;
    }

    void Play()
    {
        try
        {
            string dll = At("gowc_engine.dll");
            var p = Game();
            if (p != null) { if (!Native.Inject(p.Handle, dll)) throw new Exception("the engine didn't load into the running game"); return; }
            if (port == "" || !File.Exists(Path.Combine(port, "gow1.exe")))
                using (var d = new OpenFileDialog { Title = "Where is the port's gow1.exe?", Filter = "gow1.exe|gow1.exe" })
                {
                    if (d.ShowDialog(this) != DialogResult.OK) return;
                    port = Path.GetDirectoryName(d.FileName);
                    File.WriteAllText(At("port.txt"), port);
                }
            Native.StartWithDll(Path.Combine(port, "gow1.exe"), port, dll);
        }
        catch (Exception e) { MessageBox.Show(this, e.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Error); }
    }

    void NewMod()
    {
        int i = 1;
        while (File.Exists(At("mods\\my mod " + i + ".js"))) i++;
        string f = At("mods\\my mod " + i + ".js");
        File.WriteAllText(f, "// Save this file and it starts again in the running game. GUIDE.md lists what a mod can do.\r\n"
            + "on('frame', dt => {\r\n    if (input.pressed('H')) {\r\n        kratos.heal();\r\n        ui.message('Healed');\r\n    }\r\n});\r\n");
        Process.Start("notepad.exe", "\"" + f + "\"");
    }

    [STAThread]
    static void Main(string[] args)
    {
        if (args.Length == 2 && args[0] == "--start")       // for tests: the port's folder, no window
        {
            Native.StartWithDll(Path.Combine(args[1], "gow1.exe"), args[1], At("gowc_engine.dll"));
            return;
        }
        if (args.Length == 1 && args[0] == "--add")         // the same for a game that runs
        {
            Environment.ExitCode = Game() != null && Native.Inject(Game().Handle, At("gowc_engine.dll")) ? 0 : 1;
            return;
        }
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        Application.Run(new EngineForm());
    }
}
