#!/bin/sh
# push a build to the switch over ftp (sys-ftpd etc) so you don't have to pull the sd card
# usage: tools/ftp-install.sh <ip[:port]> [--boot]
#   --boot adds boot2.flag. set FTP_USER / FTP_PASS if your server needs a login,
#   CURL_OPTS for anything else (like --interface en0). keeps your existing config.ini
set -eu

[ $# -ge 1 ] || { sed -n '2,5p' "$0"; exit 1; }
HOST=$1
case "$HOST" in *:*) ;; *) HOST="$HOST:5000" ;; esac
BOOT=${2:-}

ROOT=$(cd "$(dirname "$0")/.." && pwd)
CONTENTS=atmosphere/contents/4200000000005350
URL="ftp://$HOST"

ftp() {
    # shellcheck disable=SC2086
    curl -sS --globoff --ftp-create-dirs ${FTP_USER:+-u "$FTP_USER:${FTP_PASS:-}"} ${CURL_OPTS:-} "$@"
}

put() {
    ftp -T "$1" "$URL/$2"
    echo "  $2"
}

for f in "$ROOT/sysmodule/sys-speaker.nsp" "$ROOT/app/sys-speaker.nro"; do
    [ -f "$f" ] || { echo "no $f, run make first" >&2; exit 1; }
done

echo "uploading to $HOST"
put "$ROOT/sysmodule/sys-speaker.nsp" "$CONTENTS/exefs.nsp"
put "$ROOT/dist/$CONTENTS/toolbox.json" "$CONTENTS/toolbox.json"
put "$ROOT/app/sys-speaker.nro" "switch/sys-speaker/sys-speaker.nro"

if ftp -o /dev/null "$URL/config/sys-speaker/config.ini" 2>/dev/null; then
    echo "  config/sys-speaker/config.ini kept"
else
    put "$ROOT/dist/config/sys-speaker/config.ini" "config/sys-speaker/config.ini"
fi

if [ "$BOOT" = "--boot" ]; then
    : | ftp -T - "$URL/$CONTENTS/flags/boot2.flag"
    echo "  $CONTENTS/flags/boot2.flag"
fi

echo "done"
