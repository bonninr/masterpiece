using System; using System.Collections.Generic; using System.Drawing; using System.Drawing.Imaging; using System.Runtime.InteropServices; using System.Text; using System.Threading;
public class Win { public IntPtr Handle; public string Title; public int X, Y, W, H; public bool OnTop; public override string ToString() { return string.Format("'{0}' {1},{2} {3}x{4}{5}", Title, X, Y, W, H, OnTop ? " on top" : ""); } }
public static class Hand {
  [StructLayout(LayoutKind.Sequential)] public struct PT { public int x, y; }
  [StructLayout(LayoutKind.Sequential)] public struct RC { public int l, t, r, b; }
  [StructLayout(LayoutKind.Sequential)] public struct PointerInfo { public uint type, id, frame, flags; public IntPtr device, target; public PT at, himetric, raw, himetricRaw; public uint time, history; public int input; public uint keys; public ulong counter; public uint change; }
  [StructLayout(LayoutKind.Sequential)] public struct TouchInfo { public PointerInfo p; public uint touchFlags, mask; public RC contact, contactRaw; public uint orientation, pressure; }
  [DllImport("user32.dll", SetLastError = true)] static extern bool InitializeTouchInjection(uint most, uint mode);
  [DllImport("user32.dll", SetLastError = true)] static extern bool InjectTouchInput(uint count, [In] TouchInfo[] contacts);
  [DllImport("user32.dll")] static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] static extern void mouse_event(uint flags, int x, int y, uint data, UIntPtr extra);
  [DllImport("user32.dll")] static extern bool SetProcessDPIAware();
  delegate bool Each(IntPtr h, IntPtr p);
  [DllImport("user32.dll")] static extern bool EnumWindows(Each e, IntPtr p);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RC r);
  [DllImport("user32.dll")] static extern int GetWindowLong(IntPtr h, int i);
  [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int ht, uint flags);
  [DllImport("user32.dll")] static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] static extern IntPtr WindowFromPoint(PT at);
  [DllImport("user32.dll")] static extern IntPtr GetAncestor(IntPtr h, uint which);
  // The title of the window that lies on top at this place of the screen.
  public static string At(int x, int y) { var h = GetAncestor(WindowFromPoint(new PT { x = x, y = y }), 2); var s = new StringBuilder(300); GetWindowText(h, s, 300); return s.ToString(); }
  [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] public struct Mode { [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string device; public ushort spec, driver, size, extra; public uint fields; public int px, py; public uint orientation, fixedOutput; public short color, duplex, yres, tt, collate; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string form; public ushort logPixels; public uint bits, w, h, flags, hz, a, b, c, d, e, f, g, i; }
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern bool EnumDisplaySettingsW(string dev, int n, ref Mode m);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int ChangeDisplaySettingsW(ref Mode m, uint flags);
  public static string Start(int w, int h) {
    SetProcessDPIAware(); string seen = ""; var m = new Mode(); m.size = (ushort)Marshal.SizeOf(typeof(Mode)); int got = -99;
    for (int n = 0; EnumDisplaySettingsW(null, n, ref m); ++n) { string s = m.w + "x" + m.h; if (!seen.Contains(s)) seen += s + " "; if (m.w == w && m.h == h && got != 0) { m.fields = 0x180000; got = ChangeDisplaySettingsW(ref m, 0); } }
    bool touch = InitializeTouchInjection(2, 3); return "modes " + seen + "| " + w + "x" + h + " gave " + got + " | touch injection " + touch + " " + (touch ? 0 : Marshal.GetLastWin32Error());
  }
  public static List<Win> Windows(int pid) {
    var all = new List<Win>();
    EnumWindows((h, p) => { uint of; GetWindowThreadProcessId(h, out of); if (of != pid || !IsWindowVisible(h)) return true; var s = new StringBuilder(300); GetWindowText(h, s, 300); RC r; GetWindowRect(h, out r);
      all.Add(new Win { Handle = h, Title = s.ToString(), X = r.l, Y = r.t, W = r.r - r.l, H = r.b - r.t, OnTop = (GetWindowLong(h, -20) & 8) != 0 }); return true; }, IntPtr.Zero);
    return all;
  }
  public static void Place(IntPtr h, int x, int y, int w, int ht) { SetWindowPos(h, IntPtr.Zero, x, y, w, ht, 0x14); Thread.Sleep(300); }
  public static void Close(IntPtr h) { PostMessage(h, 0x10, IntPtr.Zero, IntPtr.Zero); Thread.Sleep(700); }
  public static void Front(IntPtr h) { SetForegroundWindow(h); Thread.Sleep(200); }
  public static void Point(int x, int y) { SetCursorPos(x, y); mouse_event(1, 0, 0, 0, UIntPtr.Zero); Thread.Sleep(150); }
  public static void Click(int x, int y, bool right) { Point(x, y); mouse_event(right ? 8u : 2u, 0, 0, 0, UIntPtr.Zero); Thread.Sleep(80); mouse_event(right ? 16u : 4u, 0, 0, 0, UIntPtr.Zero); Thread.Sleep(150); }
  static void Finger(int x, int y, uint flags) {
    var t = new TouchInfo(); t.p.type = 2; t.p.id = 0; t.p.at.x = x; t.p.at.y = y; t.p.flags = flags; t.mask = 7; t.orientation = 90; t.pressure = 32000; t.contact.l = x - 4; t.contact.r = x + 4; t.contact.t = y - 4; t.contact.b = y + 4;
    if (!InjectTouchInput(1, new[] { t })) throw new Exception("InjectTouchInput " + Marshal.GetLastWin32Error());
  }
  public static void Tap(int x, int y, int ms) { Finger(x, y, 0x10006); for (int left = ms; left > 0; left -= 20) { Thread.Sleep(20); Finger(x, y, 0x20006); } Finger(x, y, 0x40000); Thread.Sleep(150); }
  // The middle of everything on the screen drawn in this colour.
  public static int[] Find(int r, int g, int b) {
    int w = System.Windows.Forms.Screen.PrimaryScreen.Bounds.Width, h = System.Windows.Forms.Screen.PrimaryScreen.Bounds.Height, n = 0, x0 = w, y0 = h, x1 = -1, y1 = -1;
    using (var bmp = new Bitmap(w, h, PixelFormat.Format32bppRgb)) { using (var gr = Graphics.FromImage(bmp)) gr.CopyFromScreen(0, 0, 0, 0, bmp.Size);
      var d = bmp.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.ReadOnly, PixelFormat.Format32bppRgb); var px = new int[w * h]; Marshal.Copy(d.Scan0, px, 0, px.Length); bmp.UnlockBits(d); int want = (r << 16) | (g << 8) | b;
      for (int i = 0; i < px.Length; ++i) if ((px[i] & 0xffffff) == want) { ++n; int x = i % w, y = i / w; x0 = Math.Min(x0, x); x1 = Math.Max(x1, x); y0 = Math.Min(y0, y); y1 = Math.Max(y1, y); } }
    return n < 200 ? new int[0] : new[] { (x0 + x1) / 2, (y0 + y1) / 2, n };
  }
  public static void Shot(string path) { var b = System.Windows.Forms.Screen.PrimaryScreen.Bounds; using (var bmp = new Bitmap(b.Width, b.Height)) { using (var g = Graphics.FromImage(bmp)) g.CopyFromScreen(0, 0, 0, 0, bmp.Size); bmp.Save(path, ImageFormat.Png); } }
}