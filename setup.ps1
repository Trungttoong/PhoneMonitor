# One-time setup on a new Windows PC: installs toolchains (winget) and downloads
# FFmpeg, Dear ImGui, Gradle and the Android SDK packages into the expected folders.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$root = $PSScriptRoot
$tp = "$root\third_party"
New-Item -ItemType Directory -Force $tp | Out-Null

function Need($cmd, $wingetId, $override) {
    if (Get-Command $cmd -ErrorAction SilentlyContinue) { return }
    Write-Host "Installing $wingetId..." -ForegroundColor Cyan
    if ($override) { winget install --id $wingetId -e --accept-source-agreements --accept-package-agreements --override $override }
    else { winget install --id $wingetId -e --accept-source-agreements --accept-package-agreements }
}

# --- toolchains
if (-not (Test-Path "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe")) {
    Need 'cl.exe' 'Microsoft.VisualStudio.2022.BuildTools' '--wait --passive --norestart --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended'
}
if (-not (Test-Path 'C:\Program Files\CMake\bin\cmake.exe')) { Need 'cmake' 'Kitware.CMake' $null }
if (-not (Get-ChildItem 'C:\Program Files\Eclipse Adoptium' -Directory -ErrorAction SilentlyContinue | Where-Object Name -like 'jdk-17*')) {
    Need 'javac' 'EclipseAdoptium.Temurin.17.JDK' $null
}

function Fetch($url, $dest) { curl.exe -sSL --retry 3 -o $dest $url; if ($LASTEXITCODE) { throw "download failed: $url" } }

# --- FFmpeg (LGPL shared build)
if (-not (Test-Path "$tp\ffmpeg\include")) {
    Write-Host 'Downloading FFmpeg...' -ForegroundColor Cyan
    Fetch 'https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/download/latest/ffmpeg-n8.1-latest-win64-lgpl-shared-8.1.zip' "$tp\ffmpeg.zip"
    Expand-Archive "$tp\ffmpeg.zip" $tp -Force; Remove-Item "$tp\ffmpeg.zip"
    Get-ChildItem $tp -Directory -Filter 'ffmpeg-n8*' | Rename-Item -NewName ffmpeg
}
# --- Dear ImGui
if (-not (Test-Path "$tp\imgui\imgui.cpp")) {
    Write-Host 'Downloading Dear ImGui...' -ForegroundColor Cyan
    Fetch 'https://github.com/ocornut/imgui/archive/refs/tags/v1.93.1.zip' "$tp\imgui.zip"
    Expand-Archive "$tp\imgui.zip" $tp -Force; Remove-Item "$tp\imgui.zip"
    Get-ChildItem $tp -Directory -Filter 'imgui-*' | Rename-Item -NewName imgui
}
# --- libusb (AOA raw USB)
if (-not (Test-Path "$tp\libusb\include\libusb.h")) {
    Write-Host 'Downloading libusb...' -ForegroundColor Cyan
    New-Item -ItemType Directory -Force "$tp\libusb" | Out-Null
    Fetch 'https://github.com/libusb/libusb/releases/download/v1.0.30/libusb-1.0.30.7z' "$tp\libusb.7z"
    tar.exe -xf "$tp\libusb.7z" -C "$tp\libusb"; Remove-Item "$tp\libusb.7z"
}
# --- Gradle
if (-not (Test-Path "$tp\gradle-8.7\bin\gradle.bat")) {
    Write-Host 'Downloading Gradle...' -ForegroundColor Cyan
    Fetch 'https://services.gradle.org/distributions/gradle-8.7-bin.zip' "$tp\gradle.zip"
    Expand-Archive "$tp\gradle.zip" $tp -Force; Remove-Item "$tp\gradle.zip"
}
# --- Android SDK
$sdk = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { "$env:LOCALAPPDATA\Android\Sdk" }
if (-not (Test-Path "$sdk\cmdline-tools\latest\bin\sdkmanager.bat")) {
    Write-Host 'Downloading Android command-line tools...' -ForegroundColor Cyan
    New-Item -ItemType Directory -Force "$sdk\cmdline-tools" | Out-Null
    Fetch 'https://dl.google.com/android/repository/commandlinetools-win-11076708_latest.zip' "$tp\clt.zip"
    Expand-Archive "$tp\clt.zip" "$sdk\cmdline-tools" -Force; Remove-Item "$tp\clt.zip"
    Rename-Item "$sdk\cmdline-tools\cmdline-tools" latest
}
$env:JAVA_HOME = (Get-ChildItem 'C:\Program Files\Eclipse Adoptium' -Directory | Where-Object Name -like 'jdk-17*' | Select-Object -First 1).FullName
$sm = "$sdk\cmdline-tools\latest\bin\sdkmanager.bat"
(1..20 | ForEach-Object { 'y' }) -join "`n" | & $sm --licenses | Out-Null
& $sm 'platform-tools' 'platforms;android-34' 'build-tools;34.0.0' | Out-Null

Write-Host ''
Write-Host 'Setup xong. Neu muon APK cung chu ky voi ban cu, copy release.keystore + keystore.properties vao android\' -ForegroundColor Yellow
Write-Host 'Build: powershell -ExecutionPolicy Bypass -File build.ps1' -ForegroundColor Green
