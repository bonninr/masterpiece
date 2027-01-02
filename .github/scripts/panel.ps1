# panel.ps1 -Exe <program> -Name <label>: presses "Control Panel" of the sound card in Settings, twice with nothing else
# open and twice with the Combinations window open, and looks which window lies on top where the card's panel is
param([string]$Exe, [string]$Name)
. "$PSScriptRoot\common.ps1"
Begin $Exe 'D:\two\OrganDefinitions\TwoScreens.Organ_Hauptwerk_xml' 'Two-Screens-4711' "pagewindow 1 40 560 900 420 -1 0 0`n" @() 8
[Hand]::Place($main.Handle, 0, 0, 950, 540); $page = Win 'Right jamb*'; if ($page) { [Hand]::Place($page.Handle, 0, 560, 950, 480) }
$table = New-Object System.Collections.ArrayList
function Panels($scene) {
  if (-not (Menu 'Settings', 'General...')) { return }
  $s = Win 'Settings'; if (-not $s) { Write-Host 'no Settings window'; return }
  [Hand]::Place($s.Handle, 960, 40, 940, 640); [void](Press 'Audio'); [void](Press 'Device'); Start-Sleep 1
  foreach ($kind in 'returns at once', 'holds its caller') {
    $before = (Win 'Settings').OnTop
    if (-not (Press 'Control Panel')) { return }
    Start-Sleep -Milliseconds 1500
    $panel = Win 'Test card panel'; $seen = [Hand]::At(1400, 400); $during = (Win 'Settings').OnTop
    [Hand]::Shot("$out\$Name-$($scene -replace '[^A-Za-z]+', '-')-$($kind -replace '[^A-Za-z]+', '-').png")
    if ($panel) { [Hand]::Close($panel.Handle) }; Start-Sleep -Milliseconds 800; $s = Win 'Settings'
    [void]$table.Add([pscustomobject]@{ open = $scene; panel = $kind; opened = [bool]$panel; 'in front' = $seen; 'Settings on top before' = $before; during = $during; after = $(if ($s) { $s.OnTop } else { 'closed' }) })
  }
  $s = Win 'Settings'; if ($s) { [Hand]::Close($s.Handle) }
}
Panels 'Settings alone'
if (Menu 'Window', 'Combinations') { Write-Host ('windows: ' + ((Wins | ForEach-Object { $_.ToString() }) -join ' | ')); Panels 'Settings and Combinations' }
Write-Host ($table | Format-Table -AutoSize | Out-String -Width 220)
End
