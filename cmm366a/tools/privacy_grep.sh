#!/bin/sh
# Refuse a commit that carries LAN addresses, local paths, MACs, the Wi-Fi credentials from
# secrets/wifi, the MQTT broker and passwords from secrets/mqtt and secrets/mqtt-test, or the
# private names in secrets/private-names (host names and the like, one per line; kept out of the
# repo so this script doesn't publish them). Checks the staged text files.
# Prints file:line only, never the match.
#   tools/privacy_grep.sh && git commit
cd "$(git rev-parse --show-toplevel)" || exit 1
fail=0
tmp=$(mktemp) || exit 1
trap 'rm -f "$tmp"' EXIT

# Fixed strings from secrets/wifi (values of ssid= and password=), read here, never printed.
sec=$(mktemp) || exit 1
trap 'rm -f "$tmp" "$sec"' EXIT
if [ -f secrets/wifi ]; then
  sed -n -e 's/^ssid=//p' -e 's/^password=//p' secrets/wifi | sed 's/\r$//' | grep -v '^$' > "$sec"
fi
# The broker's name and password (secrets/mqtt), the test broker's password (secrets/mqtt-test).
for f in secrets/mqtt secrets/mqtt-test; do
  [ -f "$f" ] && sed -n -e 's/^host=//p' -e 's/^password=//p' "$f" | sed 's/\r$//' | grep -v '^$' >> "$sec"
done
if [ -f secrets/private-names ]; then
  sed 's/\r$//' secrets/private-names | grep -v '^$' >> "$sec"
else
  echo "privacy grep: secrets/private-names is missing (host names won't be checked)" >&2
fi

# Patterns (extended regex): private IPv4 ranges, home paths ([r] keeps this line from matching
# itself), MACs bare or with : or - separators. Documentation ranges 192.0.2.x, 198.51.100.x,
# 203.0.113.x do not match.
pat='(^|[^0-9.])(10\.[0-9]+\.[0-9]+\.[0-9]+|192\.168\.|172\.(1[6-9]|2[0-9]|3[01])\.[0-9]+\.)|/Use[r]s/|(^|[^0-9A-Fa-f])[0-9A-Fa-f]{12}([^0-9A-Fa-f]|$)|([0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}'

git diff --cached --name-only --diff-filter=d | while IFS= read -r f; do
  [ -f "$f" ] || continue
  grep -Iq . "$f" 2>/dev/null || continue          # skip binary and empty files
  { grep -nIE "$pat" "$f" | cut -d: -f1 | sed "s|^|$f:|"
    [ -s "$sec" ] && grep -niIF -f "$sec" "$f" | cut -d: -f1 | sed "s|^|$f:|"
  } >> "$tmp"
done

if [ -s "$tmp" ]; then
  echo "privacy grep: hits (file:line):"
  sort -u "$tmp"
  exit 1
fi
echo "privacy grep clean"
