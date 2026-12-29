$ErrorActionPreference = "Stop"

$Repo = "KnightShadows/Igris"
$AssetName = "igris-windows-x64.zip"
$InstallDir = Join-Path $env:USERPROFILE ".igris\bin"
$TempDir = Join-Path ([System.IO.Path]::GetTempPath()) ("igris-install-" + [System.Guid]::NewGuid().ToString("N"))

Write-Host "Installing IGRIS..." -ForegroundColor Cyan

try {
    New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
    New-Item -ItemType Directory -Force -Path $TempDir | Out-Null

    $ReleaseUrl = "https://github.com/$Repo/releases/latest/download/$AssetName"
    $ZipPath = Join-Path $TempDir $AssetName

    Write-Host "Downloading $ReleaseUrl ..."
    Invoke-WebRequest -Uri $ReleaseUrl -OutFile $ZipPath -UseBasicParsing

    Write-Host "Extracting to $InstallDir ..."
    $ExtractDir = Join-Path $TempDir "extracted"
    New-Item -ItemType Directory -Force -Path $ExtractDir | Out-Null
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [System.IO.Compression.ZipFile]::ExtractToDirectory($ZipPath, $ExtractDir)

    function Install-BinaryFile {
        param([string]$Source, [string]$Destination)
        $OldPath = "$Destination.old"
        if (Test-Path $OldPath) {
            Remove-Item -Path $OldPath -Force -ErrorAction SilentlyContinue
        }
        try {
            Copy-Item -Path $Source -Destination $Destination -Force
        } catch {
            # Windows locks running executables/DLLs against overwrite, but allows renaming.
            if (Test-Path $Destination) {
                Move-Item -Path $Destination -Destination $OldPath -Force
            }
            Copy-Item -Path $Source -Destination $Destination -Force
        }
    }

    $ExePath = Join-Path $ExtractDir "igris.exe"
    if (-not (Test-Path $ExePath)) {
        throw "igris.exe was not found in the downloaded archive."
    }
    Install-BinaryFile -Source $ExePath -Destination (Join-Path $InstallDir "igris.exe")

    $SafeDll = Join-Path $ExtractDir "igris_safe.dll"
    if (Test-Path $SafeDll) {
        Install-BinaryFile -Source $SafeDll -Destination (Join-Path $InstallDir "igris_safe.dll")
    }

    # Add install directory to the User PATH if missing, preserving REG_EXPAND_SZ
    $EnvKey = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey("Environment", $true)
    $UserPath = $EnvKey.GetValue("Path", "", [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
    $NormalizedInstall = $InstallDir.TrimEnd('\', '/').ToLowerInvariant()
    $HasEntry = $false
    if ($UserPath) {
        foreach ($Entry in ($UserPath -split ";")) {
            $Trimmed = $Entry.Trim()
            if (-not $Trimmed) { continue }
            $Expanded = [Environment]::ExpandEnvironmentVariables($Trimmed).TrimEnd('\', '/').ToLowerInvariant()
            if ($Expanded -eq $NormalizedInstall) {
                $HasEntry = $true
                break
            }
        }
    }
    if (-not $HasEntry) {
        $NewPath = if ($UserPath) { "$UserPath;$InstallDir" } else { $InstallDir }
        $EnvKey.SetValue("Path", $NewPath, [Microsoft.Win32.RegistryValueKind]::ExpandString)
        Write-Host "Added $InstallDir to your User PATH." -ForegroundColor Green
    }
    $EnvKey.Close()

    # Update current session PATH immediately so `igris` works right away
    if (($env:Path -split ";") -notcontains $InstallDir) {
        $env:Path = "$env:Path;$InstallDir"
    }

    Write-Host ""
    Write-Host "IGRIS installed successfully!" -ForegroundColor Green
    Write-Host "Run 'igris doctor' or 'igris --help' right now." -ForegroundColor White
}
finally {
    if (Test-Path $TempDir) {
        Remove-Item -Recurse -Force $TempDir -ErrorAction SilentlyContinue
    }
}
