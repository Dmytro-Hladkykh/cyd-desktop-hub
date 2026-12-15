param(
    [string]$Source = "https://github.com/Dmytro-Hladkykh/cyd-desktop-hub/releases/latest/download",
    [switch]$Uninstall,
    [switch]$NoLaunch
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

$AppName   = "CYD Desktop Hub"
$AssetName = "CYD-Desktop-Hub.exe"
$InstallDir = Join-Path $env:LOCALAPPDATA "Programs\$AppName"
$ExePath   = Join-Path $InstallDir "$AppName.exe"
$Shortcut  = Join-Path ([Environment]::GetFolderPath("Programs")) "$AppName.lnk"
$RunKey    = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"
$UninstKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\CYDDesktopHub"
$Uk = (Get-UICulture).TwoLetterISOLanguageName -eq "uk"

function Say([string]$En, [string]$UkB64, [string]$Color = "Gray", [string]$Arg = "") {
    $text = if ($Uk) { [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($UkB64)) } else { $En }
    Write-Host ($text.Replace("{0}", $Arg)) -ForegroundColor $Color
}

function Stop-App {
    Get-Process -Name $AppName -ErrorAction SilentlyContinue | Stop-Process -Force -PassThru -ErrorAction SilentlyContinue | Wait-Process -Timeout 5 -ErrorAction SilentlyContinue
}

function Get-Asset([string]$Name, [string]$Target) {
    if (Test-Path -LiteralPath $Source -PathType Container) {
        Copy-Item -LiteralPath (Join-Path $Source $Name) -Destination $Target -Force
    } else {
        Invoke-WebRequest -Uri "$Source/$Name" -OutFile $Target -UseBasicParsing
    }
}

function Get-VerifiedApp {
    $tmp = Join-Path ([IO.Path]::GetTempPath()) ("cyd-desktop-hub-" + [Guid]::NewGuid().ToString("N"))
    New-Item -ItemType Directory -Path $tmp | Out-Null
    try {
        $exe = Join-Path $tmp $AssetName
        $sums = Join-Path $tmp "SHA256SUMS.txt"
        Say "Downloading {0}..." "0JfQsNCy0LDQvdGC0LDQttGD0Y4gezB9Li4u" "Gray" $AppName
        Get-Asset $AssetName $exe
        Get-Asset "SHA256SUMS.txt" $sums
        $line = Get-Content -LiteralPath $sums | Where-Object { $_ -match ("\s\*?" + [regex]::Escape($AssetName) + "$") } | Select-Object -First 1
        if (-not $line) { throw "SHA256SUMS.txt has no entry for $AssetName" }
        $expected = ($line.Trim() -split "\s+")[0]
        if ($expected -notmatch "^[0-9a-fA-F]{64}$") { throw "Invalid SHA-256 entry in SHA256SUMS.txt" }
        $actual = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
        if ($actual -ne $expected) {
            throw "Checksum mismatch for $AssetName (expected $expected, got $actual). Nothing was installed."
        }
        Say "Checksum OK." "0JrQvtC90YLRgNC+0LvRjNC90LAg0YHRg9C80LAg0LfQsdGW0LPQsNGU0YLRjNGB0Y8u" "DarkGreen"
        return $exe
    } catch {
        Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
        throw
    }
}

function Install-App {
    $freshInstall = -not (Test-Path -LiteralPath $ExePath)
    $downloaded = Get-VerifiedApp
    $tmpDir = Split-Path $downloaded
    try {
        Stop-App
        New-Item -ItemType Directory -Path $InstallDir -Force | Out-Null
        Move-Item -LiteralPath $downloaded -Destination $ExePath -Force
    } finally {
        Remove-Item -LiteralPath $tmpDir -Recurse -Force -ErrorAction SilentlyContinue
    }
    Unblock-File -LiteralPath $ExePath

    New-Item -ItemType Directory -Path (Split-Path $Shortcut) -Force | Out-Null
    $shell = New-Object -ComObject WScript.Shell
    $lnk = $shell.CreateShortcut($Shortcut)
    $lnk.TargetPath = $ExePath
    $lnk.WorkingDirectory = $InstallDir
    $lnk.IconLocation = "$ExePath,0"
    $lnk.Description = $AppName
    $lnk.Save()

    if ($freshInstall) {
        New-Item -Path $RunKey -Force | Out-Null
        New-ItemProperty -Path $RunKey -Name $AppName -Value ('"' + $ExePath + '" --background') -PropertyType String -Force | Out-Null
    }

    $qApp = $AppName.Replace("'", "''")
    $qRun = $RunKey.Replace("'", "''")
    $qLnk = $Shortcut.Replace("'", "''")
    $qUni = $UninstKey.Replace("'", "''")
    $qDir = $InstallDir.Replace("'", "''")
    $uninstaller = Join-Path $InstallDir "uninstall.ps1"
    $self = @"
`$ErrorActionPreference = 'SilentlyContinue'
Get-Process -Name '$qApp' | Stop-Process -Force -PassThru | Wait-Process -Timeout 5
Remove-ItemProperty -Path '$qRun' -Name '$qApp'
Remove-Item -LiteralPath '$qLnk' -Force
Remove-Item -Path '$qUni' -Recurse -Force
Set-Location `$env:TEMP
Remove-Item -LiteralPath '$qDir' -Recurse -Force
"@
    Set-Content -LiteralPath $uninstaller -Value $self -Encoding UTF8

    New-Item -Path $UninstKey -Force | Out-Null
    $version = (Get-Item -LiteralPath $ExePath).VersionInfo.ProductVersion
    $props = @{
        DisplayName     = $AppName
        DisplayIcon     = "$ExePath,0"
        DisplayVersion  = $(if ($version) { $version } else { "1.0.0" })
        Publisher       = $AppName
        InstallLocation = $InstallDir
        UninstallString = 'powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "' + $uninstaller + '"'
        NoModify        = 1
        NoRepair        = 1
    }
    foreach ($k in $props.Keys) {
        $type = if ($props[$k] -is [int]) { "DWord" } else { "String" }
        New-ItemProperty -Path $UninstKey -Name $k -Value $props[$k] -PropertyType $type -Force | Out-Null
    }

    Say "CYD Desktop Hub installed to {0}" "Q1lEIERlc2t0b3AgSHViINCy0YHRgtCw0L3QvtCy0LvQtdC90L4g0LIgezB9" "Green" $InstallDir
    if ($freshInstall) {
        Say "Start menu shortcut created, starts with Windows." "0K/RgNC70LjQuiDRgyDQvNC10L3RjiDCq9Cf0YPRgdC6wrsg0YHRgtCy0L7RgNC10L3Qviwg0LfQsNC/0YPRgdC60LDRlNGC0YzRgdGPINGA0LDQt9C+0Lwg0LcgV2luZG93cy4=" "Green"
    } else {
        Say "Start menu shortcut updated (autostart setting preserved)." "0K/RgNC70LjQuiDRgyDQvNC10L3RjiDCq9Cf0YPRgdC6wrsg0L7QvdC+0LLQu9C10L3QviAo0LDQstGC0L7Qt9Cw0L/Rg9GB0Log0LfQsdC10YDQtdC20LXQvdC+KS4=" "Green"
    }
    if (-not $NoLaunch) {
        Start-Process -FilePath $ExePath
        Say "The app is starting - look for its icon in the tray." "0JfQsNGB0YLQvtGB0YPQvdC+0Log0LfQsNC/0YPRgdC60LDRlNGC0YzRgdGPIOKAlCDRiNGD0LrQsNC50YLQtSDQudC+0LPQviDQt9C90LDRh9C+0Log0YMg0YLRgNC10Zcu" "Cyan"
    }
}

function Uninstall-App {
    Stop-App
    Remove-ItemProperty -Path $RunKey -Name $AppName -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $Shortcut -Force -ErrorAction SilentlyContinue
    Remove-Item -Path $UninstKey -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $InstallDir -Recurse -Force -ErrorAction SilentlyContinue
    Say "CYD Desktop Hub removed. Settings in %APPDATA%\CYD Desktop Hub were kept." "Q1lEIERlc2t0b3AgSHViINCy0LjQtNCw0LvQtdC90L4uINCd0LDQu9Cw0YjRgtGD0LLQsNC90L3RjyDQsiAlQVBQREFUQSVcQ1lEIERlc2t0b3AgSHViINC30LHQtdGA0LXQttC10L3Qvi4=" "Green"
}

try {
    if ($Uninstall) { Uninstall-App } else { Install-App }
} catch {
    Say "Installation failed: {0}" "0J/QvtC80LjQu9C60LAg0LLRgdGC0LDQvdC+0LLQu9C10L3QvdGPOiB7MH0=" "Red" $_.Exception.Message
    if ($PSScriptRoot) { exit 1 }
}
