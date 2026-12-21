# Run from PowerShell in the development worktree. No install or network access.
param([switch]$PackageOnly)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$deps = Join-Path $root 'tools/native-deps'
$env:GRADLE_USER_HOME = "$deps/.gradle-home"
$env:ANDROID_USER_HOME = "$deps/.android-home"
$signing = Join-Path $root 'opentv-native/android/key.properties'
$info = Get-Content "$PSScriptRoot/pkg/appinfo-beta.json" -Raw | ConvertFrom-Json
Push-Location "$PSScriptRoot/android"
try {
    if (!$PackageOnly) {
        & "$deps/gradle-8.11.1/bin/gradle.bat" assembleBetaRelease --offline "-PsigningProperties=$signing"
        if ($LASTEXITCODE) { throw 'Beta build failed' }
    }
    $dir = 'app/build/outputs/apk/beta/release'
    $meta = Get-Content "$dir/output-metadata.json" -Raw | ConvertFrom-Json
    $build = $meta.elements[0]
    if ($meta.applicationId -ne 'app.opentv.tv.beta' -or $meta.applicationId -ne $info.id -or
        $build.versionCode -ne $info.versionCode -or $build.versionName -ne $info.version) {
        throw 'Unexpected Beta package or version'
    }
    $apk = "$dir/app-beta-release.apk"
    $sdk = ((Get-Content local.properties | Select-String '^sdk.dir=').Line -replace '^sdk.dir=','').Replace('\:',':').Replace('\\','\')
    & "$sdk/build-tools/35.0.0/apksigner.bat" verify $apk
    if ($LASTEXITCODE) { throw 'Beta signature verification failed' }
    $out = New-Item -ItemType Directory -Force "../dist/$($info.version)"
    $track = if ($info.version -like '*-recovery.*') { 'recovery' } elseif ($info.version -match '^\d+\.\d+\.\d+$') { 'stable' } else { 'beta' }
    $apkName = "OpenTV-$track.apk"
    Copy-Item $apk "$out/$apkName"
    [ordered]@{
        applicationId = $info.id
        appName = $info.title
        versionCode = $info.versionCode
        versionName = $info.version
        channel = $track
        releaseNotes = $info.releaseNotes
        file = $apkName
        apkUrl = if ($track -eq 'beta') { "https://raw.githubusercontent.com/onetwoflick/OpenTV/v3-development/$apkName" } else { $null }
        sha256 = (Get-FileHash $apk).Hash.ToLowerInvariant()
    } | ConvertTo-Json | Set-Content "$out/version-$track.json" -Encoding utf8
    Get-Content "$out/version-$track.json"
} finally { Pop-Location }
