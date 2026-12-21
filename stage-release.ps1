# Verify a local release and optionally stage it for OpenTV Beta on a paired TV.
# No installation, Git operation or publishing is performed here.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Manifest, [string]$Serial)
$ErrorActionPreference = 'Stop'
$path = (Resolve-Path -LiteralPath $Manifest).Path
$item = Get-Content -Raw -LiteralPath $path | ConvertFrom-Json
$track = $item.channel
if ($track -notin 'beta','recovery','stable' -or $item.applicationId -cne 'app.opentv.tv.beta' -or
    $item.file -cne "OpenTV-$track.apk" -or (Split-Path $path -Leaf) -cne "version-$track.json") {
    throw 'Wrong track, package, or file name'
}
$code = [int]$item.versionCode
$version = $item.versionName
if (($track -eq 'beta' -and $version -notmatch '^\d+\.\d+\.\d+-beta\.\d+$') -or
    ($track -eq 'stable' -and $version -notmatch '^\d+\.\d+\.\d+$') -or
    ($track -eq 'recovery' -and $version -ne "3.2.11-recovery.$code")) { throw 'Unexpected version' }
$apk = Join-Path (Split-Path $path) $item.file
if ((Get-FileHash -LiteralPath $apk).Hash -ne $item.sha256) { throw 'Checksum mismatch' }
$sdk = ((Get-Content "$PSScriptRoot/android/local.properties" | Select-String '^sdk.dir=').Line -replace '^sdk.dir=','').Replace('\:',':').Replace('\\','\')
$tools = "$sdk/build-tools/35.0.0"
$signer = & "$tools/apksigner.bat" verify --print-certs $apk | Select-String 'certificate SHA-256 digest:'
if ($LASTEXITCODE -or "$signer" -notmatch 'digest: a35f809cdb18402166e21d7b016efd83e23aba99e733f5c1a6983a4dde3d497e$') { throw 'Unexpected signer' }
$package = & "$tools/aapt.exe" dump badging $apk | Select-String '^package:'
if ($LASTEXITCODE -or !("$package".StartsWith("package: name='app.opentv.tv.beta' versionCode='$code' versionName='$version' "))) { throw 'APK metadata mismatch' }
"Verified $track $version ($code)"
if (!$Serial) { return }
function Invoke-ReleaseAdb {
    & "$sdk/platform-tools/adb.exe" -s $Serial @args
    if ($LASTEXITCODE) { throw "ADB staging failed during $($args[0])" }
}
$installed = Invoke-ReleaseAdb shell pm list packages --show-versioncode app.opentv.tv.beta
if ("$installed" -notmatch '^package:app\.opentv\.tv\.beta versionCode:(\d+)') { throw 'Install the Beta app first' }
if ($code -le [int]$Matches[1]) { throw 'A higher build number is required' }
$dir = '/sdcard/Android/data/app.opentv.tv.beta/files/releases'
Invoke-ReleaseAdb shell mkdir -p $dir
Invoke-ReleaseAdb push $apk "$dir/$track.part"
$remote = Invoke-ReleaseAdb shell sha256sum "$dir/$track.part"
if (("$remote" -split '\s+')[0] -ne $item.sha256) { throw 'TV checksum mismatch' }
Invoke-ReleaseAdb push $path "$dir/$track.json.part"
Invoke-ReleaseAdb shell mv "$dir/$track.part" "$dir/$($item.file)"
Invoke-ReleaseAdb shell mv "$dir/$track.json.part" "$dir/version-$track.json"
"Staged $version on $Serial. No installation requested."
