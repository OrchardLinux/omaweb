#!/usr/bin/env bash
# Exercise the real listener, including the cross-compiling emulator.
set -eu
root=$(mktemp -d "${TMPDIR:-/tmp}/omaweb-XXXXXX")
pid=
cleanup() {
    if [[ -n $pid ]]; then
        kill "$pid" 2>/dev/null || true
        wait "$pid" || true
    fi
    rm -rf "$root"
}
trap cleanup EXIT
export XDG_RUNTIME_DIR=$root HOME=$root XDG_CACHE_HOME=$root/cache XDG_DATA_HOME=$root/data
export XDG_CONFIG_HOME=$root/config OMAWEB_CONFIG_DIR=$root/config/omaweb
unset OMAWEB_PROFILE OMAWEB_SCREENSHOT OMAWEB_ENABLE_CONTROL
"$@" --daemon --idle-trim-minutes 5 &
pid=$!
for ((i=0; i<100; ++i)); do
    [[ -S $root/omaweb.socket ]] && break
    kill -0 "$pid"
    sleep 0.05
done
"$@" --ping
"$@" --hidden --idle-trim-minutes 0
"$@" --ping
if "$@" --app-id other --ping; then
    echo "A web app reached the browser socket" >&2
    exit 1
fi
[[ ! -e $root/data/omaweb && ! -e $root/cache/omaweb/filters ]]
if grep -Eq 'libomaweb_ui|libWPEWebKit' "/proc/$pid/maps"; then
    echo "Idle listener loaded the browser engine" >&2
    exit 1
fi
"$@" --quit
wait "$pid"
pid=
[[ ! -e $root/omaweb.socket ]]
