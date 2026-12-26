#!/bin/bash
# Tests the built Mac app on a Mac: runs it, plays the phone against it, and takes pictures. Uses TextEdit and moves the pointer.
cd "$(dirname "$0")/.."; T=build/mactest; mkdir -p $T/cls; A="build/mac/dmg/PC Remote.app/Contents/MacOS/PC Remote"
swiftc test/probe.swift -o $T/probe & javac -encoding UTF-8 -d $T/cls phone/src/in/rishik/pcremote/Link.java test/M.java; wait
osascript -e 'tell app "System Events" to tell appearance preferences to set dark mode to false' || true
"$A" & P=$!; sleep 3; screencapture -x $T/light.png
osascript -e 'tell app "System Events" to tell appearance preferences to set dark mode to true' || true; sleep 2; screencapture -x $T/dark.png
CODE=$(defaults read "PC Remote" Code 2>/dev/null || defaults read in.rishik.pcremote.mac Code)
touch $T/note.txt; open -a TextEdit $T/note.txt; sleep 3
osascript -e 'tell application "System Events" to tell process "TextEdit" to set {position, size} of window 1 to {{100, 100}, {1200, 700}}' || true; sleep 1
java -Dfile.encoding=UTF-8 -Dsun.jnu.encoding=UTF-8 -cp $T/cls M "$CODE" $T/probe; R=$?
screencapture -x $T/after.png
t() { ps -o cputime= -p $P; }; echo "idle: cpu $(t)"; sleep 8; echo "8 s later: cpu $(t), memory $(ps -o rss= -p $P) KB"
kill $P; exit $R
