#!/bin/sh
# Builds dist/PC Remote.exe and dist/PC-Remote.apk on Ubuntu 24.04. Needs:
# apt install aapt apksigner zipalign dalvik-exchange android-sdk-platform-23 gcc-mingw-w64-x86-64 openjdk-21-jdk
set -e
cd "$(dirname "$0")"; mkdir -p build/cls dist; rm -rf build/cls/*
( cd pc; x86_64-w64-mingw32-windres app.rc ../build/app.o
  x86_64-w64-mingw32-gcc -municode -mwindows -O2 -s -static -Wall -Wextra -Wno-missing-field-initializers pcremote.c ../build/app.o -o "../dist/PC Remote.exe" -lws2_32 -lbcrypt -lgdi32 -lgdiplus -ldwmapi -lpowrprof -ladvapi32 -lole32 -loleaut32 -luuid -lcfgmgr32 )
J=/usr/lib/android-sdk/platforms/android-23/android.jar
javac -nowarn -source 8 -target 8 -bootclasspath $J -d build/cls $(find phone/src -name '*.java')
dalvik-exchange --dex --min-sdk-version=26 --output=build/classes.dex build/cls
rm -f build/u.apk; aapt package -f -M phone/AndroidManifest.xml -S phone/res -A phone/assets -I $J -0 arsc -F build/u.apk
( cd build; aapt add u.apk classes.dex >/dev/null ); zipalign -f -p 4 build/u.apk build/a.apk
[ -f signing.p12 ] || keytool -genkeypair -keystore signing.p12 -storetype PKCS12 -storepass pcremote -alias k -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=PC Remote"
apksigner sign --ks signing.p12 --ks-pass pass:pcremote --out dist/PC-Remote.apk build/a.apk
