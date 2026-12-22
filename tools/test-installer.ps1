# Install, upgrade and uninstall, for real, on a machine nobody minds.
#
#   pwsh tools/test-installer.ps1 dist/benctagger-...-setup.exe
#
# Needs administrator rights. Meant for the build runner.

param([Parameter(Mandatory)][string]$Setup)
$ErrorActionPreference = 'Stop'
$setup = (Resolve-Path $Setup).Path
$dir   = "$env:ProgramFiles\BENCO\BENCtagger"
$menu  = "$env:ProgramData\Microsoft\Windows\Start Menu\Programs\BENCtagger"
$desk  = "$env:PUBLIC\Desktop\BENCtagger.lnk"
$reg   = 'HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\BENCtagger'
$open  = 'HKLM:\Software\Classes\Applications\benctagger.exe'

function Check($what, $ok) {
    if (-not $ok) { throw "FAIL $what" }
    Write-Host "  ok  $what"
}
function Install {
    $p = Start-Process $setup '/S' -Wait -PassThru
    Check "setup returned $($p.ExitCode)" ($p.ExitCode -eq 0)
    $p = Start-Process "$dir\benctagger.exe" '--version' -Wait -PassThru
    Check "the installed program runs" ($p.ExitCode -eq 0)
    foreach ($f in 'LICENSE', 'NOTICE', 'BINARY-LICENCE.txt', 'uninstall.exe') {
        Check $f (Test-Path "$dir\$f")
    }
    Check 'Start Menu' (Test-Path "$menu\BENCtagger.lnk")
    Check 'desktop shortcut' (Test-Path $desk)
    Check 'Apps & Features' ((Get-ItemProperty $reg).InstallLocation -eq $dir)
    Check 'Open with' ((Get-ItemProperty "$open\SupportedTypes").PSObject.Properties.Name -contains '.mp3')
}

Write-Host 'fresh install'
Install

Write-Host 'upgrade'
# README.md is one the old uninstaller removes and setup puts back; the song
# is somebody's, and has to outlive both the upgrade and the uninstall.
Set-Content "$dir\README.md" 'from the old version'
Set-Content "$dir\mine.mp3" 'a song'
Install
Check 'old files replaced' ((Get-Content "$dir\README.md" -Raw) -notmatch 'from the old version')
Check 'a song saved there is kept' (Test-Path "$dir\mine.mp3")

Write-Host 'uninstall'
Start-Process "$dir\uninstall.exe" '/S' -Wait
# It copies itself elsewhere and returns, so what it does has to be waited for.
for ($i = 0; $i -lt 60 -and (Test-Path $reg); $i++) { Start-Sleep -Milliseconds 500 }
Check 'program gone' (-not (Test-Path "$dir\benctagger.exe"))
Check 'registry gone' (-not ((Test-Path $reg) -or (Test-Path $open)))
Check 'shortcuts gone' (-not ((Test-Path $menu) -or (Test-Path $desk)))
Check 'the song is still there' (Test-Path "$dir\mine.mp3")
Remove-Item "$dir\mine.mp3"
