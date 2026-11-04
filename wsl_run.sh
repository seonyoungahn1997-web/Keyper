#!/usr/bin/env bash
# Build Keyper.exe with the MinGW-w64 cross compiler inside WSL and start it
# through WSL's Windows interop.
#   bash wsl_run.sh            build, then run the DEMO UI (no real keyboard capture)
#   bash wsl_run.sh --normal   build, then run with Raw Input (no AI model -> protection error)
#   bash wsl_run.sh --build    build only
set -euo pipefail
cd "$(dirname "$0")"

CC=${CC:-x86_64-w64-mingw32-gcc}
if ! command -v "$CC" >/dev/null 2>&1; then
    echo "MinGW-w64 compiler not found. Install it with: sudo apt install -y gcc-mingw-w64-x86-64" >&2
    exit 1
fi

mkdir -p build
"$CC" -std=c17 -O2 -Wall -Wextra -Wpedantic -Werror -Iinclude -static-libgcc \
    src/keyper.c src/keyper_store.c src/keyper_ai.c src/raw_input.c src/tray_notify.c src/win_main.c \
    -municode -mwindows -lcomctl32 -lshell32 -ladvapi32 -lgdi32 -luser32 \
    -o build/Keyper.exe
echo "Built: build/Keyper.exe"

# Start through Windows "start" so the window outlives this WSL session.
exe=$(wslpath -w build/Keyper.exe)
case "${1:-}" in
    --build) exit 0 ;;
    --normal) cmd.exe /c start "" "$exe" </dev/null >/dev/null 2>&1 ;;
    *) cmd.exe /c start "" "$exe" --demo --no-raw </dev/null >/dev/null 2>&1 ;;
esac
echo "Keyper started (close the window to exit)."
