#!/usr/bin/env bash
# Build lại touchframes.dex. R8=<r8.jar của Google> bash build.sh
set -euo pipefail
cd "$(dirname "$0")"
: "${R8:?}"
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
# khung khai báo cho javac, lớp thật nằm trong cas-fod.jar của ROM gốc
mkdir -p "$t/src/org/cas/fod" "$t/lib" "$t/out"
cat > "$t/src/org/cas/fod/TouchTrigger.java" <<'J'
package org.cas.fod;
public final class TouchTrigger {
    public static native boolean near(TouchFrames.Frame f);
}
J
javac --release 11 -g:none -d "$t/lib" TouchFrames.java "$t/src/org/cas/fod/TouchTrigger.java"
java -cp "$R8" com.android.tools.r8.D8 --release --min-api 35 --classpath "$t/lib" --output "$t/out" \
  "$t/lib/org/cas/fod/TouchFrames.class" "$t/lib/org/cas/fod/TouchFrames\$Frame.class"
cp "$t/out/classes.dex" touchframes.dex
