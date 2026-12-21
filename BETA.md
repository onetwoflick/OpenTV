# OpenTV local development

Keep opentv-native on v3-native. The annotated tag v3.2.11-stable resolves to
46b5c65. The sibling backups/v3.2.11-stable directory contains the original
signed APK, release JSON files, a full Git bundle and SHA256SUMS.txt.
The backup excludes signing credentials and ignored local configuration.
Keep the existing keystore and signing properties private.

Use opentv-beta on v3-development for changes. From this folder run
`./build-beta.ps1` in PowerShell. The offline build uses the sibling
tools/native-deps and reads signing configuration from opentv-native.
A fresh worktree also needs the ignored android/local.properties and
src/core/sbkeys.h from the local setup.

Change pkg/appinfo-beta.json for each Beta release. Increase versionCode.
The signed output and local version-beta.json are in dist/<version>/.
Only install OpenTV-Beta.apk for testing. The inherited OpenTV-v3.apk
at the repository root is the original stable file. Leave it alone.
The stable flavor builds into android/app/build/outputs/apk/stable/release/.

Beta uses app.opentv.tv.beta with separate data and a local-only updater.
The Java namespace stays app.opentv.tv for JNI. No feed is published.
To return to 3.2.11, close Beta and open the original OpenTV app.
The original app retains its existing update settings. Neither a downgrade
nor a reinstall is needed. Do not publish or promote without approval.
