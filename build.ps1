# Build PhoneMonitor (Windows app + Android APK), package .\dist and release files in .\release
# First time on a new PC: run setup.ps1
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$version = '1.1.1'
$sdk = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { "$env:LOCALAPPDATA\Android\Sdk" }
if (-not $env:JAVA_HOME) {
    $jdk = Get-ChildItem "C:\Program Files\Eclipse Adoptium" -Directory -ErrorAction SilentlyContinue | Where-Object Name -like 'jdk-17*' | Select-Object -First 1
    if ($jdk) { $env:JAVA_HOME = $jdk.FullName }
}
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) { $cmake = 'C:\Program Files\CMake\bin\cmake.exe' }
if (-not (Test-Path "$root\third_party\ffmpeg\include")) { throw 'Thieu third_party - chay setup.ps1 truoc' }

Write-Host '== Windows app' -ForegroundColor Cyan
& $cmake -S "$root\windows" -B "$root\windows\build" -G 'Visual Studio 17 2022' -A x64 | Out-Null
& $cmake --build "$root\windows\build" --config Release
if ($LASTEXITCODE) { throw 'Windows build failed' }

Write-Host '== Android app' -ForegroundColor Cyan
Set-Content "$root\android\local.properties" ("sdk.dir=" + ($sdk -replace '\\', '\\'))
if (-not (Test-Path "$root\android\keystore.properties")) { Write-Host '  (khong co release.keystore -> APK ky bang khoa debug)' -ForegroundColor Yellow }
Push-Location "$root\android"
$ErrorActionPreference = 'Continue'
cmd /c "`"$root\third_party\gradle-8.7\bin\gradle.bat`" --no-daemon -q assembleRelease 2>&1" | Where-Object { $_ -notmatch 'deprecat|Xlint' }
$code = $LASTEXITCODE
$ErrorActionPreference = 'Stop'
Pop-Location
if ($code) { throw 'Android build failed' }

Write-Host '== Package dist' -ForegroundColor Cyan
$dist = "$root\dist"
New-Item -ItemType Directory -Force $dist | Out-Null
Remove-Item "$dist\*.bat", "$dist\*.old.exe", "$dist\avdevice-*.dll", "$dist\avfilter-*.dll", "$dist\avformat-*.dll" -ErrorAction SilentlyContinue
Copy-Item "$root\windows\build\Release\PhoneMonitor.exe" $dist -Force
foreach ($pattern in 'avcodec-*.dll', 'avutil-*.dll', 'swscale-*.dll', 'swresample-*.dll') {
    Copy-Item "$root\third_party\ffmpeg\bin\$pattern" $dist -Force
}
Copy-Item "$root\third_party\libusb\VS2022\MS64\dll\libusb-1.0.dll" $dist -Force
Copy-Item "$root\android\app\build\outputs\apk\release\app-release.apk" "$dist\PhoneMonitor.apk" -Force
foreach ($f in 'adb.exe', 'AdbWinApi.dll', 'AdbWinUsbApi.dll') {
    if (-not (Test-Path "$dist\$f")) { Copy-Item "$sdk\platform-tools\$f" $dist -Force }
}
Copy-Item "$root\THIRD_PARTY.md" $dist -Force

Write-Host '== Release files' -ForegroundColor Cyan
$rel = "$root\release"
New-Item -ItemType Directory -Force $rel | Out-Null
$zip = "$rel\PhoneMonitor-v$version-windows-x64.zip"
Remove-Item $zip -ErrorAction SilentlyContinue
$stage = "$env:TEMP\PhoneMonitor-v$version"
Remove-Item $stage -Recurse -ErrorAction SilentlyContinue
New-Item -ItemType Directory $stage | Out-Null
Get-ChildItem $dist -File | Copy-Item -Destination $stage
Compress-Archive -Path "$stage\*" -DestinationPath $zip
Remove-Item $stage -Recurse
Copy-Item "$dist\PhoneMonitor.apk" "$rel\PhoneMonitor-v$version.apk" -Force
Get-ChildItem $rel | ForEach-Object { '{0}  {1:N1} MB' -f $_.Name, ($_.Length / 1MB) }
Write-Host "Done -> $dist , $rel" -ForegroundColor Green
