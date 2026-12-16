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

function Stop-App {
    for ($i = 0; $i -lt 10; $i++) {
        $procs = @(Get-Process -Name $AppName -ErrorAction SilentlyContinue)
        if ($procs.Count -eq 0) { break }
        $procs | Stop-Process -Force -ErrorAction SilentlyContinue
        $procs | Wait-Process -Timeout 5 -ErrorAction SilentlyContinue
        Start-Sleep -Milliseconds 150
    }
}

function Remove-InstallDir {
    for ($i = 0; $i -lt 15; $i++) {
        if (-not (Test-Path -LiteralPath $InstallDir)) { return }
        Stop-App
        Remove-Item -LiteralPath $InstallDir -Recurse -Force -ErrorAction SilentlyContinue
        if (-not (Test-Path -LiteralPath $InstallDir)) { return }
        Start-Sleep -Milliseconds 200
    }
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
        Write-Host "Downloading $AppName..." -ForegroundColor Gray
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
        Write-Host "Checksum OK." -ForegroundColor DarkGreen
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
        New-Item -ItemType Directory -Path $InstallDir -Force | Out-Null
        for ($i = 0; $i -lt 5; $i++) {
            Stop-App
            try {
                Move-Item -LiteralPath $downloaded -Destination $ExePath -Force
                break
            } catch {
                if ($i -eq 4) { throw }
                Start-Sleep -Milliseconds 200
            }
        }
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
Remove-ItemProperty -Path '$qRun' -Name '$qApp'
Remove-Item -LiteralPath '$qLnk' -Force
Remove-Item -Path '$qUni' -Recurse -Force
Set-Location `$env:TEMP
for (`$i = 0; `$i -lt 15 -and (Test-Path -LiteralPath '$qDir'); `$i++) {
    Get-Process -Name '$qApp' | Stop-Process -Force -PassThru | Wait-Process -Timeout 5
    Remove-Item -LiteralPath '$qDir' -Recurse -Force
    if (Test-Path -LiteralPath '$qDir') { Start-Sleep -Milliseconds 200 }
}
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

    Write-Host "CYD Desktop Hub installed to $InstallDir" -ForegroundColor Green
    if ($freshInstall) {
        Write-Host "Start menu shortcut created, starts with Windows." -ForegroundColor Green
    } else {
        Write-Host "Start menu shortcut updated (autostart setting preserved)." -ForegroundColor Green
    }
    if (-not $NoLaunch) {
        Start-Process -FilePath $ExePath
        Write-Host "The app is starting - look for its icon in the tray." -ForegroundColor Cyan
    }
}

function Uninstall-App {
    Stop-App
    Remove-ItemProperty -Path $RunKey -Name $AppName -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $Shortcut -Force -ErrorAction SilentlyContinue
    Remove-Item -Path $UninstKey -Recurse -Force -ErrorAction SilentlyContinue
    Remove-InstallDir
    if (Test-Path -LiteralPath $InstallDir) {
        throw "Could not remove $InstallDir (a file is still in use)"
    }
    Write-Host "CYD Desktop Hub removed. Settings in %APPDATA%\CYD Desktop Hub were kept." -ForegroundColor Green
}

try {
    if ($Uninstall) { Uninstall-App } else { Install-App }
} catch {
    Write-Host "Installation failed: $($_.Exception.Message)" -ForegroundColor Red
    if ($PSScriptRoot) { exit 1 }
}
