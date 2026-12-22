# Pictures of the installer's pages, because the only other way to see them is
# to own a Windows machine.
#
#   pwsh tools/shoot-installer.ps1 dist/benctagger-...-setup.exe shots

param([Parameter(Mandatory)][string]$Setup, [string]$Out = 'shots')
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing, System.Windows.Forms
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$shell = New-Object -ComObject WScript.Shell

function Shoot($name) {
    $b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $bmp = New-Object System.Drawing.Bitmap $b.Width, $b.Height
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($b.Location, [System.Drawing.Point]::Empty, $b.Size)
    $bmp.Save("$Out\$name.png")
    $g.Dispose(); $bmp.Dispose()
}

$p = Start-Process (Resolve-Path $Setup).Path -PassThru
Start-Sleep 5
foreach ($page in '1-welcome', '2-licence', '3-components', '4-directory') {
    [void]$shell.AppActivate($p.Id)
    Start-Sleep 1
    Shoot $page
    $shell.SendKeys('{ENTER}')      # the last of these starts the install
    Start-Sleep 1
}
Start-Sleep 12
Shoot '5-after'
Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
