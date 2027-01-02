#!/usr/bin/env bash
# Build lại speakerstep.dex. R8=<r8.jar của Google> bash build.sh
set -euo pipefail
cd "$(dirname "$0")"
: "${R8:?}"
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
# khung khai báo cho javac, lớp thật nằm trong framework
mkdir -p "$t/src/android/media" "$t/src/android/util" "$t/lib" "$t/app" "$t/out"
cat > "$t/src/android/media/AudioSystem.java" <<'J'
package android.media;
public class AudioSystem {
    public static native boolean isStreamActive(int stream, int pastMs);
    public static native int getStreamVolumeIndex(int stream, int device);
    public static native float getStreamVolumeDB(int stream, int index, int device);
    public static native int setParameters(String kv);
}
J
cat > "$t/src/android/util/Log.java" <<'J'
package android.util;
public final class Log {
    public static native int i(String tag, String msg);
}
J
javac --release 11 -g:none -d "$t/lib" "$t"/src/android/*/*.java
javac --release 11 -g:none -cp "$t/lib" -d "$t/app" SpeakerStep.java
java -cp "$R8" com.android.tools.r8.D8 --release --min-api 35 --classpath "$t/lib" --output "$t/out" \
  "$t/app/org/cas/audio/SpeakerStep.class"
cp "$t/out/classes.dex" speakerstep.dex
