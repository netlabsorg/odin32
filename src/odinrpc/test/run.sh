pgrep -x Xvfb >/dev/null || { setsid Xvfb :77 -screen 0 1280x900x24 >/dev/null 2>&1 & sleep 2; }
cd /home/claude/odinrpc2/test; rm -f x.com.log x.log.txt
timeout -k 2 ${1:-40} /tmp/t747/w env WINEDEBUG=${D:--all} ODIN_COMTRACE=${T:-1} ODIN_TRACE=x.log wine T.EXE q > out.txt 2>&1 < /dev/null
echo rc=$?; cat out.txt | tail -${2:-25}
/tmp/t747/w wineserver -k; true
