# load-windows.ps1 -Rounds <n>: the first and the later load of one organ, with the published program and the new one in turn
# -Later: only later loads, on one cache that both programs read, once the disk has nothing left to write
param([int]$Rounds = 3, [switch]$Later)
$ErrorActionPreference = 'Stop'
$organ = 'D:\organ\LoadBench.organ'
$data = Join-Path $env:APPDATA 'Masterpiece'
$exe = @{}
foreach ($v in 'old', 'new') { $exe[$v] = @(Get-ChildItem $v -Recurse -Filter 'Masterpiece.exe')[0].FullName }
New-Item -ItemType Directory -Force $data, 'out' | Out-Null
$out = (Resolve-Path 'out').Path
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type -TypeDefinition @'
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
public class Watch {
  readonly string path; volatile bool over; readonly System.Threading.Thread thread; readonly System.Diagnostics.Stopwatch t = System.Diagnostics.Stopwatch.StartNew();
  public readonly System.Collections.Generic.List<string> Lines = new System.Collections.Generic.List<string>();
  public Watch(string log) { path = log; thread = new System.Threading.Thread(Run); thread.IsBackground = true; thread.Start(); }
  void Run() {
    long at = 0; string rest = "";
    for (;;) {
      bool last = over;
      try { using (var f = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete)) {
        if (f.Length > at) { f.Seek(at, SeekOrigin.Begin); var b = new byte[f.Length - at]; int n = f.Read(b, 0, b.Length); at += n; double ms = t.Elapsed.TotalMilliseconds;
          var parts = (rest + System.Text.Encoding.UTF8.GetString(b, 0, n)).Split('\n'); rest = parts[parts.Length - 1];
          for (int i = 0; i + 1 < parts.Length; ++i) Lines.Add(string.Format("{0,8:0} ms  {1}", ms, parts[i].TrimEnd())); } } } catch (IOException) {}
      if (last) return; System.Threading.Thread.Sleep(1);
    }
  }
  public void Stop() { over = true; thread.Join(); }
}
public static class Files {
  [DllImport("ntdll.dll")] static extern int NtSetSystemInformation(int what, ref int info, int length);
  [DllImport("kernel32.dll")] static extern IntPtr GetCurrentProcess();
  [DllImport("advapi32.dll", SetLastError = true)] static extern bool OpenProcessToken(IntPtr process, uint access, out IntPtr token);
  [DllImport("advapi32.dll", SetLastError = true, CharSet = CharSet.Unicode)] static extern bool LookupPrivilegeValue(string host, string name, out long id);
  [StructLayout(LayoutKind.Sequential, Pack = 1)] struct Privilege { public int Count; public long Id; public int Attributes; }
  [DllImport("advapi32.dll", SetLastError = true)] static extern bool AdjustTokenPrivileges(IntPtr token, bool none, ref Privilege p, int length, IntPtr before, IntPtr beforeLength);
  // Everything read stays on the disk alone: written pages go out, then the list of kept pages is emptied.
  public static string Forget() {
    IntPtr token; var p = new Privilege { Count = 1, Attributes = 2 };
    if (!OpenProcessToken(GetCurrentProcess(), 0x28, out token) || !LookupPrivilegeValue(null, "SeProfileSingleProcessPrivilege", out p.Id)) return "no token";
    AdjustTokenPrivileges(token, false, ref p, 0, IntPtr.Zero, IntPtr.Zero);
    int flush = 3, purge = 4, a = NtSetSystemInformation(80, ref flush, 4), b = NtSetSystemInformation(80, ref purge, 4);
    return "flush 0x" + a.ToString("x") + ", purge 0x" + b.ToString("x");
  }
  public static double Read(string folder, int most) {
    var t = System.Diagnostics.Stopwatch.StartNew(); long n = 0; var files = Directory.GetFiles(folder, "*.wav");
    if (most > 0 && files.Length > most) Array.Resize(ref files, most);
    Parallel.ForEach(files, new ParallelOptions { MaxDegreeOfParallelism = 8 }, f => { var b = File.ReadAllBytes(f); System.Threading.Interlocked.Add(ref n, b.Length); });
    return n / 1e6 / t.Elapsed.TotalSeconds;
  }
}
'@
function Fresh { Remove-Item -Recurse -Force "$data\*" -ErrorAction SilentlyContinue; [IO.File]::WriteAllText("$data\settings.mpglobal", "samplecache 2`ncompress 0`n") }
function Shot($name) {
  $b = [System.Windows.Forms.SystemInformation]::VirtualScreen; $i = New-Object System.Drawing.Bitmap $b.Width, $b.Height
  [System.Drawing.Graphics]::FromImage($i).CopyFromScreen($b.Location, [System.Drawing.Point]::Empty, $b.Size); $i.Save("$out\$name.png")
}
$table = New-Object System.Collections.ArrayList
function Load($which, $kind, $round, $more) {
  $name = "$kind-$round-$which"; $log = "$out\$name.log"
  $w = New-Object Watch $log
  $p = Start-Process -FilePath $exe[$which] -ArgumentList (@('--odf', $organ, '--registration', 'plenum', '--play-midi', 'none.mid', '--log', $log) + $more) -PassThru
  $null = $p.Handle; $peak = 0; $end = (Get-Date).AddMinutes(8)
  while (-not $p.WaitForExit(50)) {
    try { $p.Refresh(); $peak = [Math]::Max($peak, $p.PeakWorkingSet64) } catch {}
    if ((Get-Date) -gt $end) { Shot $name; $p.Kill(); Write-Output "${name}: stopped after 8 minutes"; Get-Content $log | Select-Object -Last 20; return }
  }
  $w.Stop(); [IO.File]::WriteAllLines("$out\$name.times.txt", $w.Lines)
  $text = Get-Content $log
  $ms = 0; foreach ($l in $text) { if ($l -match 'load: TOTAL\s+([0-9.]+) ms') { $ms = [double]$Matches[1] } }
  $cache = ($text | Select-String -Pattern '^cache: (read|saved|not written|creating)' | Select-Object -Last 1).Line
  $null = $table.Add([pscustomobject]@{ Kind = $kind; Which = $which; Ms = $ms; Cpu = $p.TotalProcessorTime.TotalSeconds; Peak = $peak / 1MB })
  Write-Output ('{0,-26} {1,8:n0} ms   processor {2,6:n1} s   peak {3,6:n0} MB   exit {4}   {5}' -f $name, $ms, $p.TotalProcessorTime.TotalSeconds, ($peak / 1MB), $p.ExitCode, $cache)
}
function Pair($kind, $round, $more, $before) {  # a first load of each, the order turned round each time
  $order = if ($round % 2) { 'old', 'new' } else { 'new', 'old' }
  foreach ($v in $order) { Fresh; & $before; Load $v $kind $round $more }
}
function Look($which) {  # the program with the organ open and stops drawn, as a picture, then closed by its own button
  $log = "$out\look-$which.log"
  $p = Start-Process -FilePath $exe[$which] -ArgumentList @('--odf', $organ, '--registration', 'plenum', '--draw-only', '--log', $log) -PassThru
  $null = $p.Handle
  foreach ($i in 1..300) { Start-Sleep -Milliseconds 500; if ((Test-Path $log) -and (Select-String -Quiet -Path $log -Pattern 'console ready')) { break } }
  Start-Sleep 3; Shot "look-$which"; $asked = $p.CloseMainWindow(); $ended = $p.WaitForExit(20000); if (-not $ended) { $p.Kill() }
  Write-Output "look ${which}: close button $asked, ended by itself $ended, exit $($p.ExitCode)"
}
$warm = { $null = [Files]::Read('D:\organ\LoadBench', 0) }
Get-CimInstance Win32_Processor | ForEach-Object { "$($_.Name), $($_.NumberOfLogicalProcessors) logical processors" }
$s = Get-MpComputerStatus -ErrorAction SilentlyContinue; $pref = Get-MpPreference -ErrorAction SilentlyContinue
"virus scanner: real-time $($s.RealTimeProtectionEnabled), left out: $($pref.ExclusionPath -join ', ')"
"files in memory: $([int][Files]::Read('D:\organ\LoadBench', 0)) MB/s, again $([int][Files]::Read('D:\organ\LoadBench', 0)) MB/s"
function Middles {
  '', 'Middle of each kind:'
  $table | Group-Object Kind | ForEach-Object {
    $m = @{}; foreach ($v in 'old', 'new') { $x = @($_.Group | Where-Object Which -eq $v | Sort-Object Ms); if ($x.Count) { $m[$v] = $x[[int][Math]::Floor(($x.Count - 1) / 2)] } }
    if ($m.old -and $m.new) { '{0,-16} published {1,7:n0} ms, new {2,7:n0} ms, {3:n2}x   processor {4,6:n1} -> {5,6:n1} s   peak {6,6:n0} -> {7,6:n0} MB' -f $_.Name, $m.old.Ms, $m.new.Ms, ($m.old.Ms / $m.new.Ms), $m.old.Cpu, $m.new.Cpu, $m.old.Peak, $m.new.Peak }
  }
}
if ($Later) {
  function Quiet { foreach ($d in 'C', 'D') { Write-VolumeCache -DriveLetter $d }; Start-Sleep 3 }  # everything written is on the disk
  foreach ($mode in 'plain', 'adaptive') {
    $more = if ($mode -eq 'adaptive') { @('--compress-samples', 'adaptive') } else { @() }
    Fresh; & $warm; Load 'new' "$mode-first" 1 $more; "disk quiet after $([int](Measure-Command { Quiet }).TotalSeconds) s"
    foreach ($r in 1..$Rounds) {
      $order = if ($r % 2) { 'old', 'new' } else { 'new', 'old' }
      foreach ($v in $order) { Load $v "quiet-$mode" $r $more }
    }
    foreach ($v in 'old', 'new') { '', "the lines of $v, $mode, with their times:"; Get-Content "$out\quiet-$mode-$Rounds-$v.times.txt" }
  }
  Middles; exit 0
}
foreach ($r in 1..$Rounds) {
  $order = if ($r % 2) { 'old', 'new' } else { 'new', 'old' }
  foreach ($v in $order) {
    Fresh; & $warm; Load $v 'first' $r @(); Load $v 'later' $r @()
    Fresh; & $warm; Load $v 'adaptive-first' $r @('--compress-samples', 'adaptive'); Load $v 'adaptive-later' $r @('--compress-samples', 'adaptive')
  }
}
# A cache of the published program, opened by the new one.
Fresh; & $warm; Load 'old' 'update-before' 1 @(); Load 'new' 'update-after' 1 @()
Look 'new'
# From the disk alone.
"forgotten: $([Files]::Forget()); 300 files then $([int][Files]::Read('D:\organ\LoadBench', 300)) MB/s"
foreach ($r in 1..[Math]::Min(2, $Rounds)) { Pair 'disk-first' $r @() { $null = [Files]::Forget() } }
# With the virus scanner watching, as on a home computer.
try {
  foreach ($e in @($pref.ExclusionPath)) { if ($e) { Remove-MpPreference -ExclusionPath $e } }
  Set-MpPreference -DisableRealtimeMonitoring $false
  foreach ($i in 1..30) { if ((Get-MpComputerStatus).RealTimeProtectionEnabled) { break }; Start-Sleep 2 }
  $on = (Get-MpComputerStatus).RealTimeProtectionEnabled; "virus scanner now: real-time $on, left out: $((Get-MpPreference).ExclusionPath -join ', ')"
  if ($on) {
    "files with the scanner: $([int][Files]::Read('D:\organ\LoadBench', 0)) MB/s, again $([int][Files]::Read('D:\organ\LoadBench', 0)) MB/s"
    foreach ($r in 1..$Rounds) { Pair 'scanner-first' $r @() {
      Set-MpPreference -DisableRealtimeMonitoring $true; Start-Sleep 3; & $warm; Set-MpPreference -DisableRealtimeMonitoring $false
      foreach ($i in 1..30) { if ((Get-MpComputerStatus).RealTimeProtectionEnabled) { break }; Start-Sleep 1 } } }
  }
} catch { "virus scanner: $_" }
Shot 'last'
Middles
