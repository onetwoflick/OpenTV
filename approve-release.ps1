# Archive the tested candidate and mark its exact commit as stable locally.
# Requires a separate approval after testing. Never moves branches or publishes.
[CmdletBinding(SupportsShouldProcess)]
param(
    [Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{7,40}$')][string]$TestedCommit,
    [switch]$Approved
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$folder = "$root/opentv-candidate-$Version"
$tag = "v$Version-stable"
$out = "$root/backups/$tag"
Push-Location $folder
try {
    $head = git rev-parse HEAD
    if (!$head -or !$head.StartsWith($TestedCommit) -or $head -ne (git rev-parse "v$Version-candidate^{commit}") -or
        (git status --porcelain)) { throw 'The candidate must match the tested commit exactly.' }
    if ((Test-Path $out) -or (git tag --list $tag)) { throw 'A stable checkpoint already exists.' }
    $release = Get-Content version-v3.json -Raw | ConvertFrom-Json
    $app = Get-Content pkg/appinfo.json -Raw | ConvertFrom-Json
    if ($release.versionName -ne $Version -or $app.version -ne $Version -or $app.versionCode -ne $release.versionCode -or
        $release.sha256 -ne (Get-FileHash OpenTV-v3.apk).Hash) { throw 'Stable release metadata mismatch.' }
    & "$PSScriptRoot/stage-release.ps1" -Manifest "dist/$Version/version-stable.json"
    if (!$PSCmdlet.ShouldProcess($head, "Create local stable checkpoint $tag")) { return }
    if (!$Approved) { throw 'Final release approval is required.' }
    New-Item -ItemType Directory -Path $out | Out-Null
    Copy-Item OpenTV-v3.apk,version-v3.json,pkg/appinfo.json,"dist/$Version/version-stable.json","dist/$Version/OpenTV-stable.apk" -Destination $out
    git tag -a $tag $head -m "Approved OpenTV $Version"
    if ($LASTEXITCODE) { throw 'Could not create stable tag.' }
    git bundle create "$out/source.bundle" "refs/tags/$tag"
    if ($LASTEXITCODE) { throw 'Bundle creation failed.' }
    git bundle verify "$out/source.bundle"
    if ($LASTEXITCODE) { throw 'Bundle verification failed.' }
    $hashes = Get-ChildItem $out -File | Get-FileHash | ForEach-Object { "$($_.Hash)  $(Split-Path $_.Path -Leaf)" }
    $hashes | Set-Content "$out/SHA256SUMS.txt"
    "Checkpoint $tag verified. No branches moved or pushed."
} finally { Pop-Location }
