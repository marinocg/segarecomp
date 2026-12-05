#!/bin/sh
# Installed as cc and c++ beside each other so the CLI finds the matching driver.
if [ "${0##*/}" = cc ]; then
  exec /usr/bin/cc "$@"
fi

# Cache only the vendored Luau sources. The generated game, mod sources and
# linked program are rebuilt for each determinism test invocation.
compile=false
vendor=false
for arg do
  case "$arg" in
    -c) compile=true ;;
    "$GITHUB_WORKSPACE"/third_party/luau/*.cpp) vendor=true ;;
  esac
done
if "$compile" && "$vendor"; then
  exec ccache /usr/bin/c++ "$@"
fi
exec /usr/bin/c++ "$@"
