#!/bin/bash
export PATH=$PATH HOME=/root DISPLAY=:9 WINEPREFIX=/tmp/wp WINEDEBUG=-all
pgrep Xvfb >/dev/null || (Xvfb :9 -screen 0 1600x900x24 >/dev/null 2>&1 &); sleep 1
pkill -f 'PC Remote.exe'; pkill notepad; sleep 1
(wine "dist/PC Remote.exe" >/dev/null 2>&1 &); sleep 7
CODE=$(wine reg query 'HKCU\Software\PCRemote' /v Code 2>/dev/null | tr -d '\r' | awk '/Code/{print $3}'); echo "code length ${#CODE}"
import -window root /tmp/w1.png
(wine notepad >/dev/null 2>&1 &); sleep 4
xdotool search --name Notepad windowmove 100 100 windowsize 700 400 2>/dev/null
mkdir -p /tmp/tc; javac -d /tmp/tc phone/src/in/rishik/pcremote/{Link,Pointer}.java test/T.java 2>&1 | grep -v Picked
timeout 100 java -cp /tmp/tc T $CODE 2>&1 | grep -v Picked
import -window root /tmp/w2.png
P=$(pgrep -f 'PC Remote.exe' | head -1); t(){ awk '{print $14+$15}' /proc/$P/stat; }; A=$(t); sleep 10; echo "idle cpu ticks in 10s: $(( $(t)-A ))"; grep VmRSS /proc/$P/status
