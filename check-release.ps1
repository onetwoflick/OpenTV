# Verify the APK and manifest as a pair before publishing from this worktree.
[CmdletBinding()]
param([ValidateSet('beta','stable','both')][string]$Track='both')
$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
try {
    $sdk = ((Get-Content android/local.properties | Select-String '^sdk.dir=').Line -replace '^sdk.dir=','').Replace('\:',':').Replace('\\','\')
    $readme = Get-Content README.md -Raw
    foreach ($edition in 'beta','stable') {
        if ($Track -ne 'both' -and $Track -ne $edition) { continue }
        if ($edition -eq 'beta') {
            $metadata = 'pkg/appinfo-beta.json'
            $manifest = 'version-beta.json'
            $apk = 'OpenTV-beta.apk'
            $branch = 'v3-development'
            $id = 'app.opentv.tv.beta'
            ./stage-release.ps1 -Manifest $manifest
        } else {
            $metadata = 'pkg/appinfo.json'
            $manifest = 'version-v3.json'
            $apk = 'OpenTV-v3.apk'
            $branch = 'v3-native'
            $id = 'app.opentv.tv'
        }
        $info = Get-Content $metadata -Raw | ConvertFrom-Json
        $release = Get-Content $manifest -Raw | ConvertFrom-Json
        $url = "https://raw.githubusercontent.com/onetwoflick/OpenTV/$branch/$apk"
        $notes = [string]$release.releaseNotes
        if ($info.id -cne $id -or $release.versionCode -ne $info.versionCode -or
            $release.versionName -cne $info.version -or $release.apkUrl -cne $url -or
            !$readme.Contains($url) -or !$readme.Contains("/$branch/$manifest") -or
            [string]::IsNullOrWhiteSpace($notes) -or
            ($notes -match '^OpenTV v([0-9.]+[0-9])\b' -and $Matches[1] -ne $info.version) -or
            ($edition -eq 'beta' -and $notes -cne $info.releaseNotes) -or
            ($edition -eq 'stable' -and $release.channel -ne $branch) -or
            (Get-FileHash $apk).Hash -ne $release.sha256) { throw "$edition release metadata mismatch" }
        $line = & "$sdk/build-tools/35.0.0/aapt.exe" dump badging $apk | Select-String '^package:'
        if ($LASTEXITCODE -or !$line.Line.StartsWith("package: name='$id' versionCode='$($info.versionCode)' versionName='$($info.version)' ")) {
            throw "$edition package or version mismatch"
        }
        if ($edition -eq 'stable') {
            $cert = & "$sdk/build-tools/35.0.0/apksigner.bat" verify --print-certs $apk | Select-String 'certificate SHA-256 digest:'
            if ($LASTEXITCODE -or "$cert" -notmatch 'a35f809cdb18402166e21d7b016efd83e23aba99e733f5c1a6983a4dde3d497e$') { throw 'Stable signer mismatch' }
        }
        "$edition release files match $($info.version) ($($info.versionCode))"
    }
} finally { Pop-Location }
