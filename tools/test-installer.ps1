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

$types = 'mp3', 'm4a', 'flac', 'ogg', 'opus', 'wav', 'wv'

# What Windows itself would put on the menus, rather than what the registry
# says: v0.1.0 had its registry entry and was on no menu.
Add-Type -TypeDefinition @'
using System; using System.Collections.Generic; using System.Runtime.InteropServices;
public static class OpenWith {
    [ComImport, Guid("F04061AC-1659-4a3f-A954-775AA57FC083"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IAssocHandler {
        void GetName([MarshalAs(UnmanagedType.LPWStr)] out string s);
        void GetUIName([MarshalAs(UnmanagedType.LPWStr)] out string s);
    }
    [ComImport, Guid("973810ae-9599-4b88-9e4d-6ee98c9552da"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IEnumAssocHandlers {
        [PreserveSig] int Next(int n, out IAssocHandler h, out int got);
    }
    [DllImport("shell32.dll", CharSet = CharSet.Unicode, PreserveSig = false)]
    static extern void SHAssocEnumHandlers(string ext, int filter, out IEnumAssocHandlers e);
    public static string[] Menu(string ext) {
        var l = new List<string>(); IEnumAssocHandlers e; IAssocHandler h; int got;
        SHAssocEnumHandlers(ext, 1, out e);   // 1: the recommended ones, which the menu lists
        while (e.Next(1, out h, out got) == 0 && got == 1) { string s; h.GetUIName(out s); l.Add(s); }
        return l.ToArray();
    }
}
'@
function OpenWithMenu($ext) { @([OpenWith]::Menu(".$ext")) }
function RightClick($ext) {
    $f = Join-Path ([IO.Path]::GetTempPath()) "menu-test.$ext"
    Set-Content $f 'x'
    $item = (New-Object -ComObject Shell.Application).NameSpace((Split-Path $f)).ParseName((Split-Path $f -Leaf))
    @($item.Verbs() | ForEach-Object { $_.Name -replace '&', '' })
}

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
    foreach ($t in $types) {
        $m = OpenWithMenu $t
        Check "Open with, .$t`: $($m -join ', ')" (@($m -eq 'BENCtagger').Count -eq 1)
        Check "right-click, .$t" (@((RightClick $t) -eq 'Edit tags with BENCtagger').Count -eq 1)
    }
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
foreach ($t in $types) {
    Check "off the menus, .$t" (-not (((OpenWithMenu $t) -contains 'BENCtagger') -or ((RightClick $t) -match 'BENCtagger')))
}
Check 'shortcuts gone' (-not ((Test-Path $menu) -or (Test-Path $desk)))
Check 'the song is still there' (Test-Path "$dir\mine.mp3")
Remove-Item "$dir\mine.mp3"
