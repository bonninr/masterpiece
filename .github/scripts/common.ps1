# common.ps1: starts the program, finds its windows, presses what has a name
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing, System.Windows.Forms, UIAutomationClient, UIAutomationTypes
Add-Type -ReferencedAssemblies System.Drawing, System.Windows.Forms -TypeDefinition ([IO.File]::ReadAllText("$PSScriptRoot\hand.cs"))
$AE = [System.Windows.Automation.AutomationElement]; $api = 'http://127.0.0.1:8099/api/v1'
$out = (New-Item -ItemType Directory -Force 'out').FullName
function Begin($exe, $odf, $stem, $organText, $more, $switches) {
  Write-Host ([Hand]::Start(1920, 1080))
  $data = Join-Path $env:APPDATA 'Masterpiece'; Remove-Item -Recurse -Force $data -ErrorAction SilentlyContinue; New-Item -ItemType Directory -Force "$data\organs" | Out-Null
  [IO.File]::WriteAllText("$data\settings.mpglobal", "samplecache 0`ncompress 0`napi 1`napiport 8099`napilocal 1`nupdatecheck 0`n")
  [IO.File]::WriteAllText("$data\organs\$stem.mporgan", "# Masterpiece per-organ settings`n$organText")
  [IO.File]::WriteAllText("$data\audio.xml", "<?xml version=`"1.0`" encoding=`"UTF-8`"?>`n`n<DEVICESETUP deviceType=`"ASIO`" audioOutputDeviceName=`"Test card`" audioInputDeviceName=`"Test card`" audioDeviceRate=`"48000.0`" audioDeviceBufferSize=`"512`"/>`n")
  $script:log = "$out\$Name.log"
  $script:p = Start-Process $exe -ArgumentList (@('--odf', $odf, '--log', $log) + $more) -PassThru
  foreach ($i in 1..600) { Start-Sleep -Milliseconds 500; try { $r = Invoke-RestMethod "$api/switches"; $list = if ($r.PSObject.Properties['items']) { @($r.items) } else { @($r | ForEach-Object { $_ }) }; if ($list.Count -ge $switches) { break } } catch {}; if ($p.HasExited) { throw "the program ended: $($p.ExitCode)" } }
  Write-Host "ready after about $($i / 2) s, $($list.Count) switches"; Start-Sleep 2
  Get-Content $log | Select-String 'audio|ASIO|device' | Select-Object -First 8 | ForEach-Object { Write-Host ('  ' + $_.Line.Substring(0, [Math]::Min(200, $_.Line.Length))) }
  $script:main = Win 'Masterpiece*'
}
function Wins { [Hand]::Windows($p.Id) }
function Win($like) { Wins | Where-Object { $_.Title -like $like } | Select-Object -First 1 }
function Ui($text) {
  $c = New-Object System.Windows.Automation.PropertyCondition($AE::NameProperty, $text)
  foreach ($w in Wins) { try { foreach ($e in $AE::FromHandle($w.Handle).FindAll([System.Windows.Automation.TreeScope]::Descendants, $c)) { $r = $e.Current.BoundingRectangle; if (-not $e.Current.IsOffscreen -and $r.Width -gt 0 -and $r.Height -gt 0 -and -not [double]::IsInfinity($r.X)) { return $e } } } catch {} }
}
function Middle($e) { $r = $e.Current.BoundingRectangle; ,@([int]($r.X + $r.Width / 2), [int]($r.Y + $r.Height / 2)) }
function Press($text) {
  $e = $null; foreach ($try in 1..15) { $e = Ui $text; if ($e) { break }; Start-Sleep -Milliseconds 200 }
  if (-not $e) { Write-Host "no '$text' found"; [Hand]::Shot("$out\$Name-no-$($text -replace '[^A-Za-z]+', '-').png"); return $false }
  $m = Middle $e; [Hand]::Click($m[0], $m[1], $false); Start-Sleep -Milliseconds 500; return $true
}
function Menu([string[]]$words) { [Hand]::Front($main.Handle); foreach ($w in $words) { if (-not (Press $w)) { return $false } }; Start-Sleep -Milliseconds 900; return $true }
function End { [Hand]::Close($main.Handle); if (-not $p.WaitForExit(10000)) { Write-Host ('still open: ' + ((Wins | ForEach-Object { $_.ToString() }) -join ' | ')); $p.Kill(); Write-Host 'the program did not close by itself' } }
