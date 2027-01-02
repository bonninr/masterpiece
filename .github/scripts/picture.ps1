# picture.ps1 -Exe <program> -Name <label> -Organ <file>: Burea on two windows with Settings open beside them, while it plays
param([string]$Exe, [string]$Name, [string]$Organ)
. "$PSScriptRoot\common.ps1"
python "$PSScriptRoot\chord.py" D:\chord.mid
(New-Object -ComObject Shell.Application).MinimizeAll(); Start-Sleep 1
Begin $Exe $Organ 'Bure-Church-Sampled-2010-updated-2023-1697346490' "pagewindow 3 1310 32 600 470 -1 0 0`npagewindow 4 1310 544 600 484 -1 0 0`ncombwindow 10 10 600 400 0`n" @('--registration', 'plenum', '--play-midi', 'D:\chord.mid') 20
Write-Host ('windows: ' + ((Wins | ForEach-Object { $_.ToString() }) -join ' | '))
Get-ChildItem "$env:APPDATA\Masterpiece\organs" | ForEach-Object { Write-Host "  $($_.Name) $($_.Length)" }
[Hand]::Place($main.Handle, 0, 0, 1300, 1030); Start-Sleep 2; [Hand]::Shot("$out\$Name-burea-start.png")
if (Menu 'Settings', 'General...') { $s = Win 'Settings'; if ($s) { [Hand]::Place($s.Handle, 560, 440, 720, 540) } }
Start-Sleep 2; [Hand]::Shot("$out\$Name-burea-settings.png")
Write-Host ('windows: ' + ((Wins | ForEach-Object { $_.ToString() }) -join ' | '))
End
