$ErrorActionPreference = "Stop"

$Repo = "KnightShadows/Igris-Browser"
$AssetName = "igris-windows-x64.zip"
$InstallDir = Join-Path $env:USERPROFILE ".igris\bin"
$TempDir = Join-Path ([System.IO.Path]::GetTempPath()) ("igris-install-" + [System.Guid]::NewGuid().ToString("N"))

Write-Host "Installing Igris Browser..." -ForegroundColor Cyan

try {
    New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
    New-Item -ItemType Directory -Force -Path $TempDir | Out-Null

    $ReleaseUrl = "https://github.com/$Repo/releases/latest/download/$AssetName"
    $ZipPath = Join-Path $TempDir $AssetName

    Write-Host "Downloading $ReleaseUrl ..."
    Invoke-WebRequest -Uri $ReleaseUrl -OutFile $ZipPath -UseBasicParsing

    Write-Host "Extracting to $InstallDir ..."
    Expand-Archive -Path $ZipPath -DestinationPath $TempDir -Force

    $ExePath = Join-Path $TempDir "igris.exe"
    if (-not (Test-Path $ExePath)) {
        throw "igris.exe was not found in the downloaded archive."
    }

    Copy-Item -Path $ExePath -Destination (Join-Path $InstallDir "igris.exe") -Force

    # Download standalone yt-dlp.exe for YouTube streaming (avoids broken Python shims)
    $YtDlpDest = Join-Path $InstallDir "yt-dlp.exe"
    if (-not (Test-Path $YtDlpDest)) {
        Write-Host "Installing standalone yt-dlp.exe for video playback..." -ForegroundColor Cyan
        try {
            Invoke-WebRequest -Uri "https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe" -OutFile $YtDlpDest -UseBasicParsing
        } catch {
            Write-Host "Warning: could not download yt-dlp.exe (you can run 'igris setup' later)." -ForegroundColor Yellow
        }
    }

    # Add install directory to the User PATH if missing
    $UserPath = [Environment]::GetEnvironmentVariable("Path", "User")
    $PathEntries = if ($UserPath) { $UserPath -split ";" } else { @() }
    if ($PathEntries -notcontains $InstallDir) {
        $NewPath = if ($UserPath) { "$UserPath;$InstallDir" } else { $InstallDir }
        [Environment]::SetEnvironmentVariable("Path", $NewPath, "User")
        Write-Host "Added $InstallDir to your User PATH." -ForegroundColor Green
    }

    # Update current session PATH as well
    if (($env:Path -split ";") -notcontains $InstallDir) {
        $env:Path = "$env:Path;$InstallDir"
    }

    Write-Host ""
    Write-Host "Igris Browser installed successfully!" -ForegroundColor Green
    Write-Host "Run 'igris' in a new terminal (or right now in this one) to launch." -ForegroundColor White
}
finally {
    if (Test-Path $TempDir) {
        Remove-Item -Recurse -Force $TempDir -ErrorAction SilentlyContinue
    }
}
