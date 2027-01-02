#!/bin/sh
# Builds the game from your own disc image: ./setup.sh "Skate It.rvz"
cd "$(dirname "$0")" || exit 1
missing=""
for tool in python3 cmake ninja clang++; do
    command -v "$tool" >/dev/null 2>&1 || missing="$missing $tool"
done
if [ -n "$missing" ]; then
    echo "Please install first:$missing"
    if command -v pacman >/dev/null 2>&1; then
        echo "  sudo pacman -S --needed python cmake ninja clang sdl3"
    elif command -v dnf >/dev/null 2>&1; then
        echo "  sudo dnf install python3 cmake ninja-build clang SDL3-devel"
    elif command -v apt-get >/dev/null 2>&1; then
        echo "  see the package list for Debian and Ubuntu in README.md"
    fi
    exit 1
fi
python3 -I tools/build_game.py "$@" || exit 1
printf 'Add the game to the application menu? [y/N] '
read -r answer
case "$answer" in y | Y | yes) sh dist/install-launcher.sh ;; esac
