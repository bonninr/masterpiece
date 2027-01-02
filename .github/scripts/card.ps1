# card.ps1: builds the stand-in sound card and puts it on this machine's list of ASIO drivers
$ErrorActionPreference = 'Stop'
& g++ -shared -static -O2 -o D:\card.dll .github\scripts\card.cpp -lole32 -luser32 -lgdi32; if ($LASTEXITCODE -ne 0) { throw 'the card does not compile' }
$id = '{7B1F7C52-5D0C-4E0B-9C0B-2B1C6E2F4A11}'
New-Item -Force -Path 'HKLM:\SOFTWARE\ASIO\Test card' | Out-Null
Set-ItemProperty 'HKLM:\SOFTWARE\ASIO\Test card' 'CLSID' $id; Set-ItemProperty 'HKLM:\SOFTWARE\ASIO\Test card' 'Description' 'Test card'
$at = "HKLM:\SOFTWARE\Classes\CLSID\$id"
New-Item -Force -Path "$at\InprocServer32" | Out-Null
Set-ItemProperty $at '(default)' 'Test card'; Set-ItemProperty "$at\InprocServer32" '(default)' 'D:\card.dll'; Set-ItemProperty "$at\InprocServer32" 'ThreadingModel' 'Apartment'
Write-Host "card: $((Get-Item D:\card.dll).Length) bytes"
