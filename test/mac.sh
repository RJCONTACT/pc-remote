#!/bin/bash
# Tests the built Mac app on a Mac: runs it, plays the phone against it, and takes pictures. Opens its own text window and moves the pointer.
cd "$(dirname "$0")/.."; T=build/mactest; mkdir -p $T/cls; A="build/mac/dmg/PC Remote.app/Contents/MacOS/PC Remote"
swiftc test/probe.swift -o $T/probe & swiftc test/pad.swift -o $T/pad & javac -encoding UTF-8 -d $T/cls phone/src/in/rishik/pcremote/Link.java test/M.java; wait
osascript -e 'tell app "System Events" to tell appearance preferences to set dark mode to false' || true
"$A" & P=$!; sleep 3; screencapture -x $T/light.png
osascript -e 'tell app "System Events" to tell appearance preferences to set dark mode to true' || true; sleep 2; screencapture -x $T/dark.png
CODE=$(defaults read "PC Remote" Code 2>/dev/null || defaults read in.rishik.pcremote.mac Code)
$T/pad & N=$!; sleep 3
java -Dfile.encoding=UTF-8 -Dsun.jnu.encoding=UTF-8 -cp $T/cls M "$CODE" $T/probe; R=$?
screencapture -x $T/after.png
t() { ps -o cputime= -p $P; }; echo "idle: cpu $(t)"; sleep 8; echo "8 s later: cpu $(t), memory $(ps -o rss= -p $P) KB"
file "$A"; echo "ran on $(uname -m), macOS $(sw_vers -productVersion)"; kill $P $N; exit $R
