#!/bin/sh
# Installs, updates, refuses a changed download and uninstalls, for real: only for a machine that is thrown away
# afterwards (GitHub's). It replaces the user's Shapeword and touches Claude's settings.
set -eu
[ "${GITHUB_ACTIONS:-}" = true ] || { echo 'Only for GitHub Actions: this replaces the Shapeword installed here.' >&2; exit 1; }
cd "$(dirname "$0")"
ok() { echo "ok: $1"; }
wrong() { echo "FAILED: $1" >&2; exit 1; }
folder="$HOME/.local/share/shapeword"
case "$(uname -s)" in
    Darwin) settings="$HOME/Library/Application Support/Claude/claude_desktop_config.json" name=Shapeword-9.9.9-macos-arm64.tar.gz ;;
    *) settings="$HOME/.config/Claude/claude_desktop_config.json" name=Shapeword-9.9.9-linux-x64.tar.gz ;;
esac
# Another server is there already, and must stay.
mkdir -p "$(dirname "$settings")"
echo '{"mcpServers": {"other": {"command": "other"}}, "theme": "dark"}' > "$settings"
holds() { python3 -c 'import json, sys; c = json.load(open(sys.argv[1])); s = c["mcpServers"]; sys.exit(not eval(sys.argv[2]))' "$settings" "$1"; }

sh install.sh --dry-run
[ ! -e "$folder" ] || wrong 'a dry run changes nothing'
ok 'a dry run changes nothing'

sh < install.sh  # as the line people paste does
"$folder/shapeword" --version | grep -q '^shapeword [0-9]' || wrong 'the program runs'
"$HOME/.local/bin/shapeword" --version > /dev/null || wrong 'the link works'
ok 'the program runs, also through the link'
[ "$(wc -c < "$HOME/Shapeword/first-picture.png")" -gt 50000 ] || wrong 'there is a first picture'
ok 'there is a first picture'
cat "$settings"
holds 's["shapeword"]["command"].endswith("/shapeword") and s["other"]["command"] == "other" and c["theme"] == "dark"' || wrong 'it is in the settings, and the rest stays'
ok 'it is in the settings, and the rest stays'

sh -s -- --no-picture < install.sh
"$folder/shapeword" --version > /dev/null || wrong 'installing again works'
ok 'installing again works'

# A download that is not what the release says.
served="$(mktemp -d)"
echo 'not the program' > "$served/$name"
printf '%064d *%s\n' 0 "$name" > "$served/SHA256SUMS.txt"
before="$(cksum < "$folder/shapeword")"
if SHAPEWORD_DOWNLOADS="file://$served" sh install.sh > "$served/said" 2>&1; then wrong 'a changed download is refused'; fi
grep -q 'does not match' "$served/said" || { cat "$served/said"; wrong 'a changed download is refused'; }
[ "$(cksum < "$folder/shapeword")" = "$before" ] || wrong 'what is installed stays'
ok 'a changed download is refused, and what is installed stays'

touch "$folder/mine.txt"
sh install.sh --uninstall
if [ -e "$folder/shapeword" ] || [ -e "$HOME/.local/bin/shapeword" ]; then wrong 'uninstalling removes it'; fi
[ -e "$folder/mine.txt" ] || wrong 'files of the user stay'
holds '"shapeword" not in s and s["other"]["command"] == "other"' || wrong 'also from the settings, and only it'
ok 'uninstalling removes it, and only it'
