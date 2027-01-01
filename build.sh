#!/bin/sh
# بناء مستخرج عرّبها: MinGW إن وُجد، وإلا clang-cl مع Windows SDK (xwin)
set -e
cd "$(dirname "$0")"
MINGW_GCC=$(command -v x86_64-w64-mingw32-gcc || command -v x86_64-w64-mingw32-gcc-win32 || true)
if [ -z "$MINGW_GCC" ] && [ -x "$HOME/workspace/.wine-tools/root/usr/bin/x86_64-w64-mingw32-gcc-win32" ]; then
  export PATH="$HOME/workspace/.wine-tools/root/usr/bin:$PATH"
  MINGW_GCC=x86_64-w64-mingw32-gcc-win32
fi
if [ -n "$MINGW_GCC" ]; then
  "$MINGW_GCC" -O2 -municode -mwindows -o ArabhaExtractor.exe src/main.c -lshell32 -lole32 -ladvapi32 -lwinhttp
  x86_64-w64-mingw32-strip ArabhaExtractor.exe 2>/dev/null || "$HOME/workspace/.wine-tools/root/usr/bin/x86_64-w64-mingw32-strip" ArabhaExtractor.exe
else
  XW=${XWIN:-$HOME/workspace/.rustdl/xwin/xwin}
  CLANG_CL=${CLANG_CL:-$HOME/workspace/.rustdl/bin/clang-cl}
  "$CLANG_CL" /nologo /O2 /MT /utf-8 -w -I"$XW/sdk/include/um" -I"$XW/sdk/include/shared" \
    -I"$XW/sdk/include/ucrt" -I"$XW/crt/include" -DUNICODE -D_UNICODE \
    /c src/main.c /Fo:/tmp/arabha-extractor.obj
  ld.lld -flavor link /nologo /out:ArabhaExtractor.exe /subsystem:windows \
    /libpath:"$XW/sdk/lib/um/x86_64" /libpath:"$XW/sdk/lib/ucrt/x86_64" \
    /libpath:"$XW/crt/lib/x86_64" /tmp/arabha-extractor.obj \
    shell32.lib ole32.lib advapi32.lib user32.lib gdi32.lib winhttp.lib
fi
ls -lh ArabhaExtractor.exe
