#!/usr/bin/env bash
# Desktop JVM integration test of production Java and C++ JNI code. No Android
# SDK required; only the SDL Activity/env getters are stand-ins.
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
java_home=${JAVA_HOME:-$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")}
${CXX:-c++} -std=c++23 -O2 -fPIC -shared -pthread -D__ANDROID__ \
    -I src -I tests/android_jni_stubs -I "$java_home/include" -I "$java_home/include/linux" \
    src/network/Http_android.cpp tests/android_jni/AndroidHttpSelfTest.cpp -o "$work/libperlin_jni_test.so"
"$java_home/bin/javac" -d "$work" platforms/android/app/src/main/java/io/perlin/client/PerlinHttp.java tests/android_jni/AndroidHttpSelfTest.java
"$java_home/bin/java" -cp "$work" io.perlin.client.AndroidHttpSelfTest "$work/libperlin_jni_test.so"
