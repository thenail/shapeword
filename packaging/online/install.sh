#!/bin/sh
# Downloads the newest Shapeword and installs it for the current user, on Linux (x64) and macOS (Apple silicon).
#
#     curl -fsSL https://shapeword.app/install.sh | sh
#
# It downloads the release's package from GitHub, compares it with the release's checksums, puts it in
# ~/.local/share/shapeword with a link in ~/.local/bin, registers it with Claude Desktop and Claude Code
# ("shapeword --setup") and makes a first picture. Run it again to update. With options:
#
#     curl -fsSL https://shapeword.app/install.sh | sh -s -- --uninstall
#
#     --dry-run     say what would be done, and change nothing
#     --no-setup    do not register it with Claude Desktop and Claude Code
#     --no-picture  do not make the first picture
#     --uninstall   take it out of the clients' settings and delete it
set -eu

say() { printf '%s\n' "$*"; }
fail() { printf 'shapeword: %s\n' "$*" >&2; exit 1; }

# All in a function, called on the last line: a download that breaks off half-way then runs nothing.
main() {
    dry_run='' setup=yes picture=yes uninstall=''
    for option in "$@"; do
        case $option in
            --dry-run) dry_run=yes ;;
            --no-setup) setup='' ;;
            --no-picture) picture='' ;;
            --uninstall) uninstall=yes ;;
            *) fail "unknown option $option (there are --dry-run, --no-setup, --no-picture and --uninstall)" ;;
        esac
    done
    folder="$HOME/.local/share/shapeword"
    link="$HOME/.local/bin/shapeword"

    if [ -n "$uninstall" ]; then
        [ -x "$folder/shapeword" ] || { say "Shapeword is not installed in $folder."; return; }
        if [ -n "$dry_run" ]; then say "Would take Shapeword out of Claude's settings and delete it from $folder."; return; fi
        "$folder/shapeword" --setup --remove
        if [ "$(readlink "$link" 2>/dev/null)" = "$folder/shapeword" ]; then rm -f "$link"; fi
        # Only what this script puts there.
        for item in shapeword README.md LICENSE THIRD_PARTY_NOTICES.md docs examples; do rm -rf "${folder:?}/$item"; done
        rmdir "$folder" 2>/dev/null || say "Files that are not Shapeword's were left in $folder."
        say 'Shapeword was uninstalled.'
        return
    fi

    case "$(uname -s) $(uname -m)" in
        'Linux x86_64') system=linux-x64 ;;
        'Darwin arm64') system=macos-arm64 ;;
        MINGW*|MSYS*|CYGWIN*) fail 'on Windows, paste this in PowerShell instead: irm https://shapeword.app/install.ps1 | iex' ;;
        *) fail "there is no package for $(uname -s) on $(uname -m) yet, only for Linux on x86_64 and macOS on Apple silicon. It can be built from source: https://github.com/thenail/shapeword" ;;
    esac
    command -v curl >/dev/null || fail 'this needs curl'
    if command -v sha256sum >/dev/null; then checksum='sha256sum'; else checksum='shasum -a 256'; fi

    # The tests put another address here.
    from="${SHAPEWORD_DOWNLOADS:-https://github.com/thenail/shapeword/releases/latest/download}"
    temp="$(mktemp -d)"
    trap 'rm -rf "$temp"' EXIT
    trap 'exit 1' HUP INT TERM

    # The list of checksums also names the newest package.
    curl -fsSL --retry 3 -o "$temp/sums" "$from/SHA256SUMS.txt" || fail 'the newest release could not be reached'
    line="$(tr -d '\r' < "$temp/sums" | grep -E "^[0-9a-f]{64} [ *]Shapeword-[0-9.]+-$system\.tar\.gz\$")" || fail "the newest release has no package for $system"
    sum="${line%% *}"
    name="${line##*[ *]}"
    version="${name#Shapeword-}"
    version="${version%-"$system".tar.gz}"
    if [ -n "$dry_run" ]; then
        say "Would download $from/$name, check it, and install Shapeword $version in $folder."
        [ -z "$setup" ] || say 'Would register it with Claude Desktop and Claude Code, keeping a copy of the settings.'
        return
    fi

    say "Downloading Shapeword $version ..."
    curl -fsSL --retry 3 -o "$temp/$name" "$from/$name" || fail 'the download failed'
    actual="$($checksum "$temp/$name")"
    [ "${actual%% *}" = "$sum" ] || fail "the download does not match the release's checksum, so nothing was installed. Try again; if it happens twice, please report it at https://github.com/thenail/shapeword/issues"
    tar -xzf "$temp/$name" -C "$temp"
    new="$temp/${name%.tar.gz}"
    # Before anything is replaced: does it start here? (An older Linux may lack the C++ library it needs.)
    "$new/shapeword" --version >/dev/null || fail 'the program does not start on this system, so nothing was installed. On an older system it can be built from source: https://github.com/thenail/shapeword'

    mkdir -p "$folder" "$HOME/.local/bin"
    for item in README.md LICENSE THIRD_PARTY_NOTICES.md docs examples; do
        rm -rf "${folder:?}/$item"
        cp -R "$new/$item" "$folder/$item"
    done
    # The program last and by renaming: one that is running goes on, and there is always a whole one.
    cp "$new/shapeword" "$folder/shapeword.new"
    mv -f "$folder/shapeword.new" "$folder/shapeword"
    if [ -L "$link" ] || [ ! -e "$link" ]; then ln -sf "$folder/shapeword" "$link"; fi
    say "Installed Shapeword $version in $folder"
    [ -z "$setup" ] || "$folder/shapeword" --setup

    shown=''
    if [ -n "$picture" ]; then
        say 'Making a first picture ...'
        # Between the marks: packaging/online/first.json, put here by packaging/online/embed.py.
        sed '/^#/d' > "$temp/first.json" <<'SCENE'
#FIRST SCENE
{"description": "A first picture: a coffee cup on a table.",
 "steps": [
  {"tool": "apply_scene", "arguments": {
    "capture": false,
    "environment": {"sky": "studio", "view_transform": "agx", "ambient": 0.55, "exposure": 0.6},
    "objects": {
      "Table": {"make": {"shape": "box", "dimensions": [2.4, 2.4, 0.04], "bevel": 0.006}, "material": "walnut", "location": [0, 0.6, -0.02]},
      "Saucer": {"make": {"lathe": [[0, 0], [0.045, 0], [0.075, 0.012], [0.074, 0.016], [0.044, 0.005], [0, 0.005]], "segments": 96}, "material": "ceramic", "on": "Table", "location": [0, 0]},
      "Cup": {"make": {"lathe": [[0, 0], [0.024, 0], [0.036, 0.02], [0.041, 0.062], [0.038, 0.062], [0.033, 0.022], [0.022, 0.005], [0, 0.005]], "segments": 96}, "material": "ceramic", "on": "Saucer", "location": [0, 0]},
      "Handle": {"make": {"tube": [[0.037, 0, 0.05], [0.06, 0, 0.052], [0.064, 0, 0.032], [0.036, 0, 0.02]], "radius": 0.0042}, "material": "ceramic", "parent": "Cup"},
      "Coffee": {"make": {"shape": "cylinder", "radius": 0.0385, "depth": 0.002, "segments": 96}, "material": {"color": "#2a1408", "roughness": 0.08}, "parent": "Cup", "location": [0, 0, 0.052]},
      "Window light": {"light": {"type": "area", "power": 22, "size": 0.6, "color": "#fff1dc"}, "location": [-0.9, 0.35, 0.6], "look_at": "Cup"},
      "Camera": {"camera": {"lens": 60, "fstop": 4, "focus_on": "Cup"}, "location": [0.1, -0.52, 0.27], "look_at": "Cup"}
    }}},
  {"tool": "render_image", "arguments": {"path": "first-picture.png", "overwrite": true, "camera": "Camera", "width": 900, "height": 600, "samples": 64, "max_seconds": 30, "device": "auto"}}
 ]}
#END
SCENE
        rm -f "$HOME/Shapeword/first-picture.png"
        if "$folder/shapeword" --run "$temp/first.json" --out "$HOME/Shapeword" > "$temp/said" 2>&1 && [ -f "$HOME/Shapeword/first-picture.png" ]; then
            shown="$HOME/Shapeword/first-picture.png"
        else
            say 'Shapeword is installed, but the first picture did not work:'
            cat "$temp/said"
        fi
    fi

    say ''
    say "Shapeword $version is ready."
    [ -z "$shown" ] || say "  First picture:  $shown"
    [ -z "$setup" ] || say '  In Claude:      restart it, then ask for something: "Build a coffee cup on a table and render it."'
    say "  Watch it build: $folder/shapeword --watch"
    say '  For an AI with a terminal, before that restart: write the tool calls in a file and run'
    say "                  $folder/shapeword --run scene.json --out pictures"
    say "                  The tools are in $folder/docs/TOOLS.md, example files in $folder/examples."
}

main "$@"
