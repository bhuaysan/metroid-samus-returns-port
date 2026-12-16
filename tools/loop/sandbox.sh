#!/bin/sh
# Run one command of the loop in a sandbox (bubblewrap).
#
# Usage: sh tools/loop/sandbox.sh [--net] [--out <dir>] [--ro <source> <target>]... <tree> -- <command...>
#
#   <tree>    the only project directory the command may write; it starts there
#   --out     a directory for the command's results, mounted at /out
#   --ro      one more path, read-only
#   --net     Pi, and the network through tools/loop/netproxy.py: the hosts of ALLOWED-HOSTS and
#             the model API. Without it there is no network at all.
#
# The command sees /usr, /etc, the Android NDK and what is named above. It does not see the home
# directory, the GitHub token, the model key or any other project.
#
# The allow-list is the one of the checkout this script lies in, never the one in <tree>: a
# session that edits its own copy gains nothing.
#
# Settings: PI_HOME (default ~/.pi/agent), MODEL_UPSTREAM (default the DeepSeek API; tests).
# Exit: the command's own; 2 for a wrong call or a missing part.
set -eu

die() { echo "sandbox: STOP $*" >&2; exit 2; }

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
PI_HOME=${PI_HOME:-$HOME/.pi/agent}
PORT=3128

for tool in bwrap socat python3 jq; do
  command -v "$tool" >/dev/null 2>&1 || die "missing program: $tool"
done

# bwrap reads its arguments from a file; "$@" keeps the command alone.
net=0 out="" tree=""
tmp=$(mktemp -d)
: >"$tmp/ro"
proxy="" box=""
trap 'rc=$?; for p in $box $proxy; do kill "$p" 2>/dev/null || true; done; rm -rf "$tmp"; exit $rc' EXIT
trap 'exit 143' INT TERM HUP

while [ $# -gt 0 ]; do
  case "$1" in
    --net) net=1; shift ;;
    --out) out=$2; shift 2 ;;
    --ro)
      [ -e "$2" ] || die "no such path: $2"
      printf '%s\0%s\0%s\0' --ro-bind "$2" "$3" >>"$tmp/ro"; shift 3 ;;
    --) shift; break ;;
    -*) die "unknown option: $1" ;;
    *) [ -z "$tree" ] || die "more than one tree: $1"; tree=$1; shift ;;
  esac
done
[ -n "$tree" ] && [ -d "$tree" ] || die "no such tree: ${tree:-none given}"
[ $# -gt 0 ] || die "no command"
tree=$(CDPATH= cd -- "$tree" && pwd -P)
[ -z "$out" ] || [ -d "$out" ] || die "no such directory: $out"

NDK="$HOME/Tools/android-sdk/ndk"
start='exec "$@"'
path=/usr/bin:/usr/sbin

# Mounts are applied in order: the home directory first, everything inside it after that.
{
  printf '%s\0' --unshare-all --die-with-parent --new-session --clearenv \
    --ro-bind /usr /usr --ro-bind /etc /etc \
    --symlink usr/bin /bin --symlink usr/sbin /sbin --symlink usr/lib /lib --symlink usr/lib64 /lib64 \
    --proc /proc --dev /dev --tmpfs /tmp --tmpfs /run --tmpfs "$HOME" \
    --bind "$tree" "$tree" --chdir "$tree"
  [ ! -d "$NDK" ] || printf '%s\0' --ro-bind "$NDK" "$NDK"
  cat "$tmp/ro"
  [ -z "$out" ] || printf '%s\0' --bind "$out" /out
} >"$tmp/args"

if [ "$net" -eq 1 ]; then
  [ -f "$PI_HOME/auth.json" ] || die "no Pi login: $PI_HOME/auth.json"
  # Pi's own files: the program read-only, and a fresh configuration that keeps the maintainer's
  # model choice and drops packages, MCP servers and the key.
  mkdir "$tmp/agent"
  jq '{defaultProvider, defaultModel, defaultThinkingLevel}' "$PI_HOME/settings.json" >"$tmp/agent/settings.json"
  base='{}'
  [ ! -f "$PI_HOME/models.json" ] || base=$(cat "$PI_HOME/models.json")
  printf '%s' "$base" | jq --arg url "http://127.0.0.1:$PORT/model" \
    '{providers: {deepseek: ((.providers.deepseek // {}) + {baseUrl: $url, apiKey: "added-by-the-proxy"})}}' \
    >"$tmp/agent/models.json"
  [ ! -f "$PI_HOME/models-store.json" ] || cp "$PI_HOME/models-store.json" "$tmp/agent/"
  printf '%s\0' --bind "$tmp/agent" "$HOME/.pi/agent" >>"$tmp/args"
  for part in bin install; do
    [ ! -d "$PI_HOME/$part" ] || printf '%s\0' --ro-bind "$PI_HOME/$part" "$HOME/.pi/agent/$part" >>"$tmp/args"
  done
  path="$HOME/.pi/agent/bin:$path"

  python3 -I "$HERE/netproxy.py" --socket "$tmp/proxy.sock" \
    --allow "$HERE/../../docs/reference/ALLOWED-HOSTS" --auth "$PI_HOME/auth.json" \
    --upstream "${MODEL_UPSTREAM:-https://api.deepseek.com}" &
  proxy=$!
  i=0
  while [ ! -S "$tmp/proxy.sock" ]; do
    kill -0 "$proxy" 2>/dev/null || { proxy=""; die "netproxy.py did not start"; }
    i=$((i + 1)); [ "$i" -le 100 ] || die "netproxy.py opened no socket"
    sleep 0.1
  done
  url="http://127.0.0.1:$PORT"
  printf '%s\0' --bind "$tmp/proxy.sock" /run/netproxy.sock \
    --setenv HTTPS_PROXY "$url" --setenv https_proxy "$url" \
    --setenv NO_PROXY 127.0.0.1,localhost --setenv no_proxy 127.0.0.1,localhost \
    --setenv PI_OFFLINE 1 >>"$tmp/args"
  start="socat TCP-LISTEN:$PORT,bind=127.0.0.1,fork,reuseaddr UNIX-CONNECT:/run/netproxy.sock &
    until socat -u OPEN:/dev/null TCP:127.0.0.1:$PORT 2>/dev/null; do sleep 0.05; done
    exec \"\$@\""
fi

printf '%s\0' --setenv HOME "$HOME" --setenv PATH "$path" --setenv USER "$(id -un)" \
  --setenv LANG C.UTF-8 --setenv TERM dumb >>"$tmp/args"

# In the background: a signal then ends the sandbox at once, not after the command.
# No input: Pi reads its standard input to the end before it starts, and one inherited from a
# timer or a pipe may never end (seen once: a session that waited 10 minutes and did nothing).
bwrap --args 3 -- sh -c "$start" sandbox "$@" 3<"$tmp/args" </dev/null &
box=$!
rc=0
wait "$box" || rc=$?
box=""
exit "$rc"
