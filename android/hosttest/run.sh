#!/bin/sh
# Tests the parts of the app that need no Android on this computer: builds the
# native library with the CMake script of the app, compiles the Java classes
# that use no Android API and runs HostTest. Needs a JDK, CMake and a C
# compiler, on Linux or macOS. The optional argument is the build directory.
set -e

here=$(cd "$(dirname "$0")" && pwd)
android=$(dirname "$here")
out=${1:-$android/build/hosttest}
if [ -z "$JAVA_HOME" ]; then
    JAVA_HOME=$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")
fi
case $(uname) in
    Darwin) system=darwin ;;
    *) system=linux ;;
esac

cmake -S "$android/app/src/main/cpp" -B "$out/native" \
    -DCMAKE_C_FLAGS="-Wall -Wextra -I$JAVA_HOME/include -I$JAVA_HOME/include/$system" \
    > /dev/null
cmake --build "$out/native" > /dev/null

classes=$android/app/src/main/java/io/github/hotege/hexreclaim
mkdir -p "$out/classes"
"$JAVA_HOME/bin/javac" -encoding UTF-8 -d "$out/classes" \
    "$classes/NativeLib.java" "$classes/Game.java" "$classes/Session.java" \
    "$classes/ComputerPlayer.java" "$classes/HexLayout.java" \
    "$here/HostTest.java"
"$JAVA_HOME/bin/java" -Xcheck:jni -Djava.library.path="$out/native" \
    -cp "$out/classes" io.github.hotege.hexreclaim.HostTest
