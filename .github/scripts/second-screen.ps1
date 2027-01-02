# second-screen.ps1 -Exe <program> -Name <label>: taps stops on the main window and on a page in a window of its own,
# with the mouse and with an injected finger, with no other window open and with each settings window open.
# What a tap did is asked of the program over its network interface, so no sound card is needed.
param([string]$Exe, [string]$Name, [int]$Touch = 0)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing, System.Windows.Forms, UIAutomationClient, UIAutomationTypes
Add-Type -ReferencedAssemblies System.Drawing, System.Windows.Forms -TypeDefinition @'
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
  [DllImport("user32.dll")] static extern IntPtr GetAncestor(IntPtr h, uint what);
  public static string At(int x, int y) { PT p; p.x = x; p.y = y; var s = new StringBuilder(300); GetWindowText(GetAncestor(WindowFromPoint(p), 2), s, 300); return s.ToString(); }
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
'@

$out = (New-Item -ItemType Directory -Force 'out').FullName
Write-Host "$Name  page window in touch mode: $Touch"
Write-Host ([Hand]::Start(1920, 1080))
$data = Join-Path $env:APPDATA 'Masterpiece'
Remove-Item -Recurse -Force $data -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force "$data\organs" | Out-Null
[IO.File]::WriteAllText("$data\settings.mpglobal", "samplecache 0`ncompress 0`napi 1`napiport 8099`napilocal 1`nupdatecheck 0`n")
[IO.File]::WriteAllText("$data\organs\Two-Screens-4711.mporgan", "# Masterpiece per-organ settings`npagewindow 1 40 560 900 420 -1 0 $Touch`n")
$log = "$out\$Name.log"
$p = Start-Process $Exe -ArgumentList '--odf', 'D:\two\OrganDefinitions\TwoScreens.Organ_Hauptwerk_xml', '--log-touches', '--log', $log -PassThru
$null = $p.Handle  # kept, or its exit code is not there later
$api = 'http://127.0.0.1:8099/api/v1'; $index = @{}
foreach ($i in 1..120) {
  Start-Sleep -Milliseconds 500
  try { $r = Invoke-RestMethod "$api/switches"; $list = if ($r.PSObject.Properties['items']) { @($r.items) } else { @($r | ForEach-Object { $_ }) }
    if ($list.Count -ge 8) { foreach ($s in $list) { $index[[string]$s.name] = [int]$s.index }; break } } catch {}
}
Write-Host ("switches: " + (($index.GetEnumerator() | Sort-Object Value | ForEach-Object { "$($_.Value)=$($_.Key)" }) -join ', '))
Start-Sleep 2
function Wins { [Hand]::Windows($p.Id) }
function Win($like) { Wins | Where-Object { $_.Title -like $like } | Select-Object -First 1 }
$main = Win 'Masterpiece*'; $page = Win 'Right jamb*'
Write-Host ("windows: " + ((Wins | ForEach-Object { $_.ToString() }) -join ' | '))
[Hand]::Place($main.Handle, 0, 0, 950, 540); [Hand]::Place($page.Handle, 0, 560, 950, 480); Start-Sleep 1
foreach ($w in $page, $main) { [Hand]::Front($w.Handle) }
[Hand]::Click(500, 575, $false); Start-Sleep -Milliseconds 300; [Hand]::Click(500, 15, $false); Start-Sleep -Milliseconds 700
[Hand]::Shot("$out\$Name-start.png")

# The stops: one on the main window, one on the page's own.
$knobs = @{ main = @{ name = 'Gedackt 8'; i = 1 }; page = @{ name = 'Flute 4'; i = 5 } }
foreach ($k in $knobs.Keys) {
  $n = $knobs[$k].i; $at = [Hand]::Find(210, 20 + 10 * $n, 30)
  if ($at.Count -eq 0) { Write-Host "the knob on the $k window is not on the screen"; [Hand]::Shot("$out\$Name-lost-$k.png") } else { $knobs[$k].x = $at[0]; $knobs[$k].y = $at[1]; Write-Host "knob on the $k window at $($at[0]),$($at[1])" }
}
function State($k) { (Invoke-RestMethod "$api/switches/$($index[$knobs[$k].name])/value").value }
function Reset($k) { Invoke-RestMethod -Method Put "$api/switches/$($index[$knobs[$k].name])/value" -ContentType 'application/json' -Body '{"value": 0}' | Out-Null; Start-Sleep -Milliseconds 120 }
$table = New-Object System.Collections.ArrayList
function Press($scene, $k, $how) {
  if (-not $knobs[$k].x) { return }
  Reset $k; $before = State $k
  if ($how -eq 'finger') { [Hand]::Tap($knobs[$k].x, $knobs[$k].y, 90) } else { [Hand]::Click($knobs[$k].x, $knobs[$k].y, $false) }
  Start-Sleep -Milliseconds 350; $after = State $k
  [void]$table.Add([pscustomobject]@{ open = $scene; window = $k; with = $how; drawn = ($before -eq 0 -and $after -eq 1) })
  Reset $k
}
function Scene($scene) {
  [Hand]::Shot("$out\$Name-$($scene -replace '[^A-Za-z]+', '-').png")
  foreach ($how in 'mouse', 'finger') { foreach ($k in 'main', 'page') { Press $scene $k $how } }
  # Two fingers' worth: the page again straight after the main window.
  Press "$scene, again" 'page' 'finger'
}
$AE = [System.Windows.Automation.AutomationElement]
function Ui($text, [switch]$Menu) {
  $c = New-Object System.Windows.Automation.PropertyCondition($AE::NameProperty, $text)
  foreach ($w in Wins) { if ($Menu -and $w.Title -ne '' -and $w.Title -ne 'menu') { continue }
    try { $e = $AE::FromHandle($w.Handle).FindFirst([System.Windows.Automation.TreeScope]::Descendants, $c); if ($e) { return $e } } catch {} }
}
function Middle($e) { $r = $e.Current.BoundingRectangle; ,@([int]($r.X + $r.Width / 2), [int]($r.Y + $r.Height / 2)) }
# Menu words, one after the other: the first in the menu bar, the last one is clicked, those between are pointed at.
function Menu([string[]]$words) {
  [Hand]::Front($main.Handle)
  for ($n = 0; $n -lt $words.Count; ++$n) {
    $e = $null; foreach ($try in 1..15) { $e = Ui $words[$n]; if ($e) { break }; Start-Sleep -Milliseconds 200 }
    if (-not $e) { Write-Host "no '$($words[$n])' found"; [Hand]::Shot("$out\$Name-no-$($words[$n] -replace '[^A-Za-z]+', '-').png"); return $false }
    $m = Middle $e; if ($n -eq 0 -or $n -eq $words.Count - 1) { [Hand]::Click($m[0], $m[1], $false) } else { [Hand]::Point($m[0], $m[1]); Start-Sleep -Milliseconds 600 }
    Start-Sleep -Milliseconds 400
  }
  Start-Sleep -Milliseconds 900
}
function Opened($like, $scene) {
  $w = Win $like; if (-not $w) { Write-Host "no window '$like' for: $scene"; [Hand]::Shot("$out\$Name-missing-$($scene -replace '[^A-Za-z]+', '-').png"); return $null }
  [Hand]::Place($w.Handle, 960, 40, 940, 640); $w = Win $like; Write-Host "open: $($w.ToString())"; return $w
}
Scene 'nothing'
$null = Menu 'Settings', 'General...'
$null = Opened 'Settings' 'Settings'
Scene 'Settings'
$w = Win 'Settings'; if ($w) { [Hand]::Close($w.Handle) }
$null = if ($Name -like 'v0.11*') { Menu 'Organ', 'Voicing...' } else { Menu 'Organ', 'Audio', 'Voicing...' }
$null = Opened 'Organ settings' 'Organ settings, Voicing'
Scene 'Organ settings, Voicing'
$w = Win 'Organ settings'; if ($w) { [Hand]::Close($w.Handle) }
Scene 'nothing, after both'
# The small Voicing panel of one stop, from the stop's own menu.
foreach ($how in 'mouse', 'finger') {
  [Hand]::Click($knobs.main.x, $knobs.main.y, $true); Start-Sleep -Milliseconds 600
  $e = Ui 'Voicing...'; if (-not $e) { $e = Ui 'Voicing' }
  if ($e) { $m = Middle $e; [Hand]::Click($m[0], $m[1], $false); Start-Sleep -Milliseconds 900; [Hand]::Shot("$out\$Name-stop-voicing-$how.png"); Press 'a stop''s Voicing, 1st press' 'page' $how; Press 'a stop''s Voicing, 2nd press' 'page' $how } else { Write-Host "no Voicing in the stop's menu"; [Hand]::Shot("$out\$Name-stop-menu.png") }
}
# The main window over the whole screen: its menus come with the mouse at the top edge.
[Hand]::Close($page.Handle); [Hand]::Front($main.Handle); [System.Windows.Forms.SendKeys]::SendWait('{F11}'); Start-Sleep -Milliseconds 1500
$main = Win 'Masterpiece*'; Write-Host "full screen: $($main.ToString())"
foreach ($kind in @(@('Settings', 'Settings', @('Settings', 'General...')), @('Organ settings', 'Organ settings', $(if ($Name -like 'v0.11*') { 'Organ', 'Voicing...' } else { 'Organ', 'Audio', 'Voicing...' })))) {
  [Hand]::Point(250, 300); [Hand]::Point(250, 0); Start-Sleep -Milliseconds 700
  $null = Menu $kind[2]; $null = Opened $kind[0] "full screen, $($kind[0])"
  # The page that had a window of its own may be back on the console.
  $at = [Hand]::Find(210, 70, 30); $knobs.main.name = 'Flute 4'; if ($at.Count -eq 0) { $at = [Hand]::Find(210, 30, 30); $knobs.main.name = 'Gedackt 8' }
  if ($at.Count -eq 0) { Write-Host 'no knob on the full screen'; [Hand]::Shot("$out\$Name-full-lost.png"); continue }
  $knobs.main.x = $at[0]; $knobs.main.y = $at[1]; [Hand]::Shot("$out\$Name-full-$($kind[0] -replace ' ', '-').png")
  foreach ($how in 'mouse', 'finger') { Press "full screen, $($kind[0])" 'main' $how; Write-Host "full screen, $($kind[0]), after the $how at $($at[0]),$($at[1]): in front at the window's place lies '$([Hand]::At(1430, 400))'" }
  $w = Win $kind[0]; if ($w) { [Hand]::Close($w.Handle) }
}
[Hand]::Front($main.Handle); [System.Windows.Forms.SendKeys]::SendWait('{F11}'); Start-Sleep -Milliseconds 1200; $main = Win 'Masterpiece*'; Write-Host "back: $($main.ToString())"
Write-Host ($table | Format-Table -AutoSize | Out-String -Width 160)
$table | Export-Csv -NoTypeInformation "$out\$Name.csv"
Write-Host '--- the log'
Get-Content $log | Select-String 'modal:|touch:' | Select-Object -Last 60 | ForEach-Object { Write-Host $_.Line.Substring(0, [Math]::Min(230, $_.Line.Length)) }
# The console is closed with Settings still open beside it: the program ends.
$null = Menu 'Settings', 'General...'; $null = Opened 'Settings' 'Settings, before the end'
[Hand]::Close($main.Handle); Start-Sleep 2; $w = Win 'Add to the favourites*'
if ($w) { Write-Host "the question before the end: $($w.ToString())"; $e = Ui 'Quit'; if ($e) { $m = Middle $e; [Hand]::Click($m[0], $m[1], $false) } else { Write-Host 'no Quit button' } }
$ended = $p.WaitForExit(10000); if ($ended) { Write-Host "the program ended with Settings open: exit code $($p.ExitCode)" }
if (-not $ended) { [Hand]::Shot("$out\$Name-closing.png"); Write-Host ("still open: " + ((Wins | ForEach-Object { $_.ToString() }) -join ' | ')); $p.Kill(); Write-Host 'the program did not close by itself' }
