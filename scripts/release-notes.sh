#!/bin/bash
# Print how to install a release. The text goes beside the zip and onto the release's page.
#   scripts/release-notes.sh <version>
set -euo pipefail
version=$1
cat <<EOF
## Install

1. Download \`Valve32-$version.app.zip\`, unzip it and move **Valve32.app** to **Applications**.
2. The app is not notarized by Apple, so macOS blocks what a browser downloaded. Allow it once, in Terminal:

   \`\`\`sh
   xattr -dr com.apple.quarantine /Applications/Valve32.app
   \`\`\`

   Or try to open it, then choose **Open Anyway** in **System Settings > Privacy & Security**.
3. Open Valve32, pick a game and click **Install**.

Needs macOS 15 or newer and Steam. The
[README](https://github.com/vakesz/Valve32-MacOS#readme) lists the games. Play on VAC servers at your own risk.

To check the download: \`shasum -a 256 -c Valve32-$version.app.zip.sha256\`
EOF
