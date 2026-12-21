# OpenTV local releases

The stable worktree is opentv-native, branch v3-native. The original checkout and
signed APK stay at v3.2.11-stable (46b5c65). The independent backup under
backups/v3.2.11-stable excludes private signing material. Never publish credentials.

## On the TV

In Beta, open Settings and select Software Update. A short OK checks the files
staged on this device. Hold OK for about half a second and release for Advanced.
The Beta and Stable tracks both target the Beta package. Open Stable launches
the separate app. Restore replaces only Beta and requires confirmation.
The recovery version uses the 3.2.11 settings layout. Use Settings > Advanced
or Software Update in that build. Android may ask for install permission.
No GitHub feed is enabled for Beta. The original app retains its old updater.

## Local development and recovery

Use PowerShell 7 in opentv-beta on v3-development. Update pkg/appinfo-beta.json
and android/app/src/beta/assets/history.txt before a new release. Run
./build-beta.ps1 offline. Use the sibling opentv-recovery checkout on v3-recovery
for 3.2.11 recovery builds. It starts at the stable tag with separate Beta identity
and release tooling. Keep the two worktrees separate. Build one at a time.
Both read signing settings from opentv-native. New worktrees need the ignored
android/local.properties and src/core/sbkeys.h from the local setup.

Reserve a higher code for recovery after each test build. After Beta 135
and recovery 136 the next pair starts at 137 and 138. Update the suffix
of the recovery version to its code. Never overwrite an existing stable tag.
The account and history storage format is unchanged. Future migrations must
preserve old keys and be checked with a recovery build before release.

Run ./stage-release.ps1 -Manifest <path-to-version-track.json> to verify only.
Add -Serial <paired-ADB-serial> to stage a higher build. This transfers the APK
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
