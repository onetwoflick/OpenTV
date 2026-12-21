# Prepare an isolated local release candidate from an explicitly approved Beta commit.
# This does not update v3-native, install anything or use the network.
[CmdletBinding(SupportsShouldProcess)]
param(
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{7,40}$')][string]$TestedCommit,
    [Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version,
    [Parameter(Mandatory)][int]$Code,
    [Parameter(Mandatory)][string]$Notes,
    [switch]$Approved
)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$root = Split-Path $PSScriptRoot
$target = "$root/opentv-candidate-$Version"
$revision = git rev-parse --verify "$TestedCommit^{commit}"
if ($LASTEXITCODE -or $revision -ne (git rev-parse HEAD) -or (git status --porcelain)) {
    throw 'Use a clean checkout of the exact tested commit.'
}
$info = Get-Content pkg/appinfo-beta.json -Raw | ConvertFrom-Json
$recovery = Get-Content ../opentv-recovery/pkg/appinfo-beta.json -Raw | ConvertFrom-Json
$stable = Get-Content ../opentv-native/pkg/appinfo.json -Raw | ConvertFrom-Json
if ($Code -le [Math]::Max([int]$info.versionCode,[int]$recovery.versionCode) -or
    $Code -le $stable.versionCode -or [version]$Version -le [version]$stable.version) { throw 'Use a newer version and code.' }
if (Test-Path $target) { throw 'Candidate already exists. No files overwritten.' }
if (!$PSCmdlet.ShouldProcess($target, "Prepare local v$Version ($Code) from $revision")) { return }
if (!$Approved) { throw 'Explicit approval of this tested release is required.' }
git worktree add -b "candidate/v$Version" $target $revision
if ($LASTEXITCODE) { throw 'Unable to create release worktree' }
Push-Location $target
try {
    Copy-Item "$PSScriptRoot/android/local.properties" android/
    Copy-Item "$PSScriptRoot/src/core/sbkeys.h" src/core/
    foreach ($path in 'pkg/appinfo.json','pkg/appinfo-beta.json') {
        $metadata = Get-Content $path -Raw | ConvertFrom-Json
        $metadata.version = $Version
        $metadata.versionCode = $Code
        if ($path -like '*-beta.json') { $metadata.releaseNotes = $Notes }
        $metadata | ConvertTo-Json | Set-Content $path -Encoding utf8
    }
    ./build-beta.ps1
    ./stage-release.ps1 -Manifest "dist/$Version/version-stable.json"
    Push-Location android
    try {
        & "$root/tools/native-deps/gradle-8.11.1/bin/gradle.bat" assembleStableRelease --offline "-PsigningProperties=$root/opentv-native/android/key.properties"
        if ($LASTEXITCODE) { throw 'Stable assembly failed' }
    } finally { Pop-Location }
    $apk = 'android/app/build/outputs/apk/stable/release/app-stable-release.apk'
    $sdk = ((Get-Content android/local.properties | Select-String '^sdk.dir=').Line -replace '^sdk.dir=','').Replace('\:',':').Replace('\\','\')
    $cert = & "$sdk/build-tools/35.0.0/apksigner.bat" verify --print-certs $apk | Select-String 'certificate SHA-256 digest:'
    if ($LASTEXITCODE -or "$cert" -notmatch 'a35f809cdb18402166e21d7b016efd83e23aba99e733f5c1a6983a4dde3d497e$') { throw 'Stable signing mismatch' }
    $pkg = & "$sdk/build-tools/35.0.0/aapt.exe" dump badging $apk | Select-String '^package:'
    if (!$pkg.Line.StartsWith("package: name='app.opentv.tv' versionCode='$Code' versionName='$Version' ")) { throw 'Wrong stable package' }
    Copy-Item $apk OpenTV-v3.apk
    $manifest = Get-Content version-v3.json -Raw | ConvertFrom-Json
    $manifest.versionName = $Version
    $manifest.versionCode = $Code
    $manifest.sha256 = (Get-FileHash $apk).Hash.ToLowerInvariant()
    $manifest.releaseNotes = $Notes
    $manifest.releaseDate = Get-Date -Format yyyy-MM-dd
    $manifest | ConvertTo-Json | Set-Content version-v3.json -Encoding utf8
    ./check-release.ps1 -Track stable
    git add pkg/appinfo.json pkg/appinfo-beta.json OpenTV-v3.apk version-v3.json
    git commit -m "Prepare v$Version from tested Beta $revision"
    if ($LASTEXITCODE) { throw 'Candidate commit failed' }
    git tag -a "v$Version-candidate" -m "Local candidate from $revision"
    if ($LASTEXITCODE) { throw 'Candidate tag failed' }
    "Prepared $target. Test both APKs before final release approval."
} finally { Pop-Location }
