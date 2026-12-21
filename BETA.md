# OpenTV local releases

The stable worktree is opentv-native, branch v3-native. The original checkout and
signed APK stay at v3.2.11-stable (46b5c65). The independent backup under
backups/v3.2.11-stable excludes private signing material. Never publish credentials.

## On the TV

The Beta track checks the public v3-development/version-beta.json at startup.
Press OK on Software Update for an immediate check. Hold OK and release for
Advanced. Approved local builds and recovery use the TV's local release inbox.
Open Stable launches the separate app. The original app retains its own updater.
The installer requires confirmation. If Android asks for install permission,
allow OpenTV Beta and repeat the check. No token is included in the APK.

## GitHub Beta distribution

Run ./build-beta.ps1 and ./stage-release.ps1 -Manifest dist/<version>/version-beta.json
without a serial to verify. Copy both OpenTV-beta.apk and version-beta.json from
that same output directory to the repository root. Run ./check-release.ps1
to verify the versions, links, release notes, package IDs, signers and hashes.
Commit them together on
v3-development with the tested source. Push only with user authorization.
Verify the public manifest, APK digest and update prompt. Leave the production
branch alone. Never put credentials in a feed URL. The version number must be
higher than the installed build for Android to offer an update.

## Local development and recovery

Use PowerShell 7 in opentv-beta on v3-development. Update pkg/appinfo-beta.json
and android/app/src/beta/assets/history.txt before a new release. Run
./build-beta.ps1 offline. Use the sibling opentv-recovery checkout on v3-recovery
for 3.2.11 recovery builds. It starts at the stable tag with separate Beta identity
and release tooling. Keep the two worktrees separate. Build one at a time.
Both read signing settings from opentv-native. New worktrees need the ignored
android/local.properties and src/core/sbkeys.h from the local setup.

Reserve a higher code for recovery after each test build. After Beta 138 and recovery 139 the next pair starts at 140 and 141. Update the suffix
of the recovery version to its code. Never overwrite an existing stable tag.
The account and history storage format is unchanged. Future migrations must
preserve old keys and be checked with a recovery build before release.

Run ./stage-release.ps1 -Manifest <path-to-version-track.json> to verify only.
For recovery or approved local builds add -Serial <paired-ADB-serial> to stage a higher build. This transfers the APK
and manifest into the Beta app's external files directory, checks the transfer,
and publishes the manifest last on that TV. It never starts installation.
The app verifies the checksum, package, signer and version before the installer.
A release can only be installed once per device at its assigned code.
If Beta cannot open, launch OpenTV from the Android launcher.

## Promotion

1. Test the signed Beta APK on TV. Check typing, Back, playback, update prompts,
   restart, and persisted settings. Record the exact commit and APK checksum.
2. Only after approval, run prepare-release.ps1 with -TestedCommit, -Version,
   -Code, -Notes and -Approved. Use -WhatIf first. This creates an isolated
   candidate worktree and builds the normal app and the Stable track for Beta.
3. Test both packages independently. Never use the daily TV's known-good
   install as a test target without permission.
4. After final approval use approve-release.ps1 with -Version, -TestedCommit
   (the candidate commit) and -Approved. It archives both APKs and tags the
   release locally. No automatic branch changes, uploads or GitHub pushes.
