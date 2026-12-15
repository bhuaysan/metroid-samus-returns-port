#!/bin/sh
# Fetch one public reference page, but only from the hosts in
# docs/reference/ALLOWED-HOSTS. The page is saved under private/reference/
# (never tracked) and one line with its URL, date and sha256 is appended to
# docs/reference/SOURCES.md.
#
# Usage: sh tools/fetch-reference.sh [--refresh] <url>
#
# A URL already listed in SOURCES.md is not fetched again unless --refresh is
# given. The downloader defaults to curl; FETCH_REFERENCE_CURL or CURL can name
# a stand-in (the tests use one and never touch the network).
#
# Refusals end with exit 1 and a "fetch-reference: STOP ..." line.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"

ALLOWED=docs/reference/ALLOWED-HOSTS
SOURCES=docs/reference/SOURCES.md
CURL=${FETCH_REFERENCE_CURL:-${CURL:-curl}}

die() {
  echo "fetch-reference: STOP $*" >&2
  exit 1
}

usage() {
  echo "usage: sh tools/fetch-reference.sh [--refresh] <url>" >&2
  exit 2
}

refresh=0
url=""
for arg in "$@"; do
  case "$arg" in
    --refresh) refresh=1 ;;
    -*) usage ;;
    *)
      [ -z "$url" ] || usage
      url=$arg
      ;;
  esac
done
[ -n "$url" ] || usage
[ -f "$ALLOWED" ] || die "missing allow-list: $ALLOWED"

# The host of a URL, lower-cased. Userinfo and a port are not the host:
# https://allowed.example@evil.example/x belongs to evil.example.
url_host() {
  case "$1" in
    *://*) rest=${1#*://} ;;
    *) rest=$1 ;;
  esac
  authority=${rest%%[/?#]*}
  authority=${authority##*@}
  case "$authority" in
    \[*) host=${authority#\[}; host=${host%%\]*} ;;
    *:*) host=${authority%%:*} ;;
    *) host=$authority ;;
  esac
  printf '%s' "$host" | tr '[:upper:]' '[:lower:]'
}

is_allowed_host() {
  want=$1
  while IFS= read -r line || [ -n "$line" ]; do
    line=${line%%#*}
    line=$(printf '%s' "$line" | tr -d ' \t\r')
    [ -n "$line" ] || continue
    line=$(printf '%s' "$line" | tr '[:upper:]' '[:lower:]')
    [ "$line" = "$want" ] && return 0
  done < "$ALLOWED"
  return 1
}

check_url() {
  u=$1
  host=$(url_host "$u")
  case "$u" in
    https://*) ;;
    *)
      echo "fetch-reference: STOP host not allowed: ${host:-$u}" >&2
      return 1
      ;;
  esac
  if [ -z "$host" ] || ! is_allowed_host "$host"; then
    echo "fetch-reference: STOP host not allowed: ${host:-$u}" >&2
    return 1
  fi
  return 0
}

# Whether SOURCES.md already lists this exact URL (not merely a URL it is a
# prefix of).
url_listed() {
  [ -f "$SOURCES" ] || return 1
  awk -v u="$1" '
    function isurl(c) { return c ~ /[A-Za-z0-9._~:\/?#\[\]@!$&()*+,;=%-]/ }
    function has(s, u,   p, b, a, n) {
      n = length(u)
      while ((p = index(s, u)) > 0) {
        b = p == 1 ? "" : substr(s, p - 1, 1)
        a = substr(s, p + n, 1)
        if (!isurl(b) && !isurl(a)) return 1
        s = substr(s, p + 1)
      }
      return 0
    }
    has($0, u) { found = 1; exit }
    END { exit(found ? 0 : 1) }
  ' "$SOURCES"
}

source_line() {
  printf -- '- <%s> — %s — sha256 %s' "$1" "$(date +%Y-%m-%d)" "$2"
}

write_source_line() {  # <url> <line> <replace: 0|1>
  u=$1
  line=$2
  replace=$3
  tmp=$tmpdir/sources.md
  mkdir -p "$(dirname "$SOURCES")"
  if [ -f "$SOURCES" ]; then
    if [ "$replace" -eq 1 ]; then
      awk -v u="$u" '
        function isurl(c) { return c ~ /[A-Za-z0-9._~:\/?#\[\]@!$&()*+,;=%-]/ }
        function has(s, u,   p, b, a, n) {
          n = length(u)
          while ((p = index(s, u)) > 0) {
            b = p == 1 ? "" : substr(s, p - 1, 1)
            a = substr(s, p + n, 1)
            if (!isurl(b) && !isurl(a)) return 1
            s = substr(s, p + 1)
          }
          return 0
        }
        !has($0, u) { print }
      ' "$SOURCES" >"$tmp"
    else
      cat "$SOURCES" >"$tmp"
    fi
  else
    printf '# Reference sources\n\n' >"$tmp"
  fi
  if [ -s "$tmp" ] && [ "$(tail -c 1 "$tmp" | wc -l)" -eq 0 ]; then
    printf '\n' >>"$tmp"
  fi
  printf '%s\n' "$line" >>"$tmp"
  mv "$tmp" "$SOURCES"
}

# A filename derived from the URL path, contained to one path component under
# the host directory.
saved_file() {
  rest=${1#https://}
  authority=${rest%%[/?#]*}
  tail=${rest#"$authority"}
  tail=${tail%%#*}
  case "$tail" in
    *\?*) path=${tail%%\?*}; query=${tail#*\?} ;;
    *) path=$tail; query="" ;;
  esac
  path=${path#/}
  case "$path" in
    ""|*/) path="${path}index" ;;
  esac
  file=$(printf '%s' "$path" | tr -c 'A-Za-z0-9._-' '_')
  case "$file" in
    ""|.|..) file=index ;;
    .*) file="_${file#.}" ;;
  esac
  if [ -n "$query" ]; then
    q=$(printf '%s' "$query" | tr -c 'A-Za-z0-9._-' '_' | cut -c1-60)
    file="${file}_q_${q}"
  fi
  printf '%s' "$file" | cut -c1-180
}

sha256_of() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$1" | awk '{print $1}'
  elif command -v shasum >/dev/null 2>&1; then
    shasum -a 256 "$1" | awk '{print $1}'
  else
    echo "fetch-reference: STOP no sha256 tool (sha256sum or shasum)" >&2
    exit 1
  fi
}

resolve_location() {  # <current url> <location> -> absolute-ish URL
  cur=$1
  loc=$2
  case "$loc" in
    https://*|http://*) printf '%s' "$loc" ;;
    //*) printf 'https:%s' "$loc" ;;
    /*)
      rest=${cur#*://}
      authority=${rest%%[/?#]*}
      printf 'https://%s%s' "$authority" "$loc"
      ;;
    *)
      rest=${cur#*://}
      authority=${rest%%[/?#]*}
      pathpart=${rest#"$authority"}
      pathpart=${pathpart%%[?#]*}
      dir=${pathpart%/*}
      printf 'https://%s%s/%s' "$authority" "$dir" "$loc"
      ;;
  esac
}

check_url "$url" || exit 1
host=$(url_host "$url")
file=$(saved_file "$url")
saved="private/reference/$host/$file"

if url_listed "$url"; then
  if [ "$refresh" -eq 0 ]; then
    if [ -f "$saved" ]; then
      echo "$saved"
      exit 0
    fi
    die "URL already listed without a saved page, use --refresh: $url"
  fi
  replace=1
else
  replace=0
fi

tmpdir=$(mktemp -d)
trap 'rm -rf "$tmpdir"' EXIT
trap 'exit 1' HUP INT TERM

current=$url
hops=0
while :; do
  check_url "$current" || exit 1
  body=$tmpdir/body
  hdr=$tmpdir/hdr
  rm -f "$body" "$hdr"
  meta=$("$CURL" -sS --proto '=https' --max-time 60 \
    -D "$hdr" -o "$body" -w '%{http_code} %{redirect_url}' "$current") ||
    die "download failed: $current"
  code=$(printf '%s\n' "$meta" | awk 'NR == 1 { print $1 }')
  redirect=$(printf '%s\n' "$meta" | awk 'NR == 1 { $1 = ""; sub(/^[ \t]+/, ""); print }')
  case "$code" in
    2??)
      [ -f "$body" ] || die "download wrote no body: $current"
      break
      ;;
    3??)
      if [ -z "$redirect" ] && [ -f "$hdr" ]; then
        redirect=$(awk '/^[Ll][Oo][Cc][Aa][Tt][Ii][Oo][Nn]:/ {
          sub(/^[^:]*:[ \t]*/, ""); sub(/\r$/, ""); print; exit
        }' "$hdr")
        [ -z "$redirect" ] || redirect=$(resolve_location "$current" "$redirect")
      fi
      if [ -z "$redirect" ]; then
        die "redirect without location: $current"
      fi
      hops=$((hops + 1))
      [ "$hops" -le 5 ] || die "too many redirects: $url"
      current=$redirect
      ;;
    *)
      die "HTTP $code: $current"
      ;;
  esac
done

mkdir -p "$(dirname "$saved")"
cp "$body" "$saved.tmp.$$"
mv "$saved.tmp.$$" "$saved"
hash=$(sha256_of "$saved")
write_source_line "$url" "$(source_line "$url" "$hash")" "$replace"
echo "$saved"
