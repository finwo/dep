#!/bin/sh

set -eu

CURL=${CURL:-curl}

[ -f .dep ] || { echo "Error: .dep file not found" >&2; exit 1; }
command -v "$CURL" >/dev/null 2>&1 || { echo "Error: curl is required" >&2; exit 1; }
command -v tar >/dev/null 2>&1 || { echo "Error: tar is required" >&2; exit 1; }

TMPD=$(mktemp -d)
trap 'rm -rf "$TMPD"' EXIT HUP INT TERM

fetch() {
  "$CURL" -fsSL --retry 3 -o "$2" "$1"
}

install_dep() {
  _name=$1
  _url=$2
  _dir="lib/$_name"

  _overlay="$TMPD/overlay.tar.gz"
  fetch "$_url" "$_overlay" || return 1
  mkdir -p "$_dir"
  tar xzk -f "$_overlay" --strip-components=1 -C "$_dir" || return 1

  if [ -f "$_dir/.dep.chain" ]; then
    _chain=$(head -n 1 "$_dir/.dep.chain" | tr -d ' \t\r\n')
    rm -f "$_dir/.dep.chain"
    if [ -n "$_chain" ]; then
      echo "Found .dep.chain, chaining to: $_chain"
      _chained="$TMPD/chained.tar.gz"
      fetch "$_chain" "$_chained" || return 1
      tar xzk -f "$_chained" --strip-components=1 -C "$_dir" || return 1
    fi
  fi

  if [ -f "$_dir/.dep.hook.postinstall" ]; then
    [ -x "$_dir/.dep.hook.postinstall" ] || chmod +x "$_dir/.dep.hook.postinstall"
    ( cd "$_dir" && ./.dep.hook.postinstall ) || return 1
  fi

  if [ -f "$_dir/.dep.export" ]; then
    while IFS= read -r _line || [ -n "$_line" ]; do
      _line=${_line%%#*}
      set -- $_line
      [ $# -ge 2 ] || continue
      _src=$1
      _dst=$2
      case $_src in
        */*) mkdir -p "lib/.dep/${_src%/*}" ;;
        *) mkdir -p lib/.dep ;;
      esac
      rm -f "lib/.dep/$_src"
      ln -s "$PWD/$_dir/$_dst" "lib/.dep/$_src" || return 1
      echo "Exported $_src -> $PWD/$_dir/$_dst"
    done < "$_dir/.dep.export"
  fi

  return 0
}

mkdir -p lib lib/.dep

while IFS= read -r _line || [ -n "$_line" ]; do
  _line=${_line%%#*}
  set -- $_line
  [ $# -ge 2 ] || continue
  name=$1
  url=$2
  dir="lib/$name"
  marker="lib/.dep/installed/$name"

  if [ -f "$marker" ] && [ -d "$dir" ]; then
    touch "$dir"
    continue
  fi

  if [ -d "$dir" ]; then
    echo "Warning: removing incomplete install of $name" >&2
    rm -rf "$dir"
  else
    rm -f "$marker"
  fi

  echo "Bootstrapping $name from $url"
  if ! install_dep "$name" "$url"; then
    echo "Error: failed to bootstrap $name" >&2
    rm -rf "$dir"
    exit 1
  fi

  case $name in
    */*) mkdir -p "lib/.dep/installed/${name%/*}" ;;
    *) mkdir -p lib/.dep/installed ;;
  esac
  : > "$marker"
done < .dep
