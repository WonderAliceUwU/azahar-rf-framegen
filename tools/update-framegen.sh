#!/usr/bin/env bash
# Brings azahar-rf's latest changes into this branch and builds the APK.
#
#   tools/update-framegen.sh              fetch azahar-rf, merge it, build
#   tools/update-framegen.sh --build      only build
#   add --install to install the APK over adb afterwards (keeps the app's data)
#
# On a merge conflict it stops: fix the files, git add them, git commit, then run it with --build.
# It never pushes. The APK is signed with this machine's Android debug key, so each build installs
# over the last one made on the same machine.
set -euo pipefail
cd "$(dirname "$0")/.."

MERGE=1
INSTALL=0
for arg in "$@"; do
    case "$arg" in
        --build) MERGE=0 ;;
        --install) INSTALL=1 ;;
        *) sed -n 2,12p "$0"; exit 2 ;;
    esac
done

if [ "$MERGE" = 1 ]; then
    if [ "$(git branch --show-current)" != framegen ]; then
        echo "Switch to the framegen branch first."
        exit 1
    fi
    if [ -n "$(git status --porcelain --untracked-files=no)" ]; then
        echo "There are uncommitted changes: commit or drop them first."
        exit 1
    fi
    git remote get-url upstream >/dev/null 2>&1 ||
        git remote add upstream https://github.com/rfandango/azahar-rf.git
    git fetch --no-tags upstream experimental
    echo "New in azahar-rf: $(git rev-list --count HEAD..upstream/experimental) commits"
    if ! git merge --no-edit upstream/experimental; then
        echo "CONFLICT: fix the files above, git add them, git commit, then: $0 --build"
        exit 1
    fi
    git submodule update --init --recursive
fi

if [ "$(uname)" = Darwin ]; then
    export JAVA_HOME="${JAVA_HOME:-/opt/homebrew/opt/openjdk@21/libexec/openjdk.jdk/Contents/Home}"
    export ANDROID_HOME="${ANDROID_HOME:-$HOME/Library/Android/sdk}"
fi
: "${JAVA_HOME:?set it to a JDK 21}" "${ANDROID_HOME:?set it to the Android SDK}"
export CMAKE_POLICY_VERSION_MINIMUM=3.5
if [ ! -f src/android/local.properties ]; then
    printf 'sdk.dir=%s\n' "$ANDROID_HOME" > src/android/local.properties
    if CMAKE="$(command -v cmake)"; then
        printf 'cmake.dir=%s\n' "$(dirname "$(dirname "$CMAKE")")" >> src/android/local.properties
    fi
fi

LOG="$(git rev-parse --absolute-git-dir)/build-framegen.log"
echo "Building (the first one takes a while)..."
if ! (cd src/android && ./gradlew assembleVanillaRelease > "$LOG" 2>&1); then
    grep -E "error:|^e: |FAILED|went wrong" -A2 "$LOG" | head -20 || true
    echo "Build failed, full log: $LOG"
    exit 1
fi
APK=src/android/app/build/outputs/apk/vanilla/release/app-vanilla-release.apk
echo "APK: $APK"
if [ "$INSTALL" = 1 ]; then
    "$ANDROID_HOME/platform-tools/adb" install -r "$APK"
fi
