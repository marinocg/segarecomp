#!/bin/sh
# The compiler of the Linux test jobs, installed as `cc` and `c++` beside each other (.github/actions/test-compiler): the hosted compiler
# behind ccache. The tests spend most of their time compiling the same generated programs and runtime sources again.
#
# The tests build in randomly named temporary directories, which are part of ccache's key through the paths in the preprocessed text. Where
# every path of a compile is absolute it is therefore run from the source's own directory, with the paths below the temporary directory
# rewritten relative to it (CCACHE_BASEDIR), so that the same files in another directory are the same compile.
real=/usr/bin/${0##*/}

compile=false move=true expect='' source=''
for arg do
  if [ -n "$expect" ]; then
    expect=''
    case "$arg" in /*) ;; *) move=false ;; esac
    continue
  fi
  case "$arg" in
    -c) compile=true ;;
    -o|-I|-isystem|-iquote|-idirafter|-include|-imacros) expect=path ;;
    -I/*|-isystem/*|-iquote/*|-o/*) ;;
    -I*|-isystem*|-iquote*|-o*|-M*|-B*|-save-temps*|@*) move=false ;;
    -*) ;;
    /*.c|/*.cpp) if [ -n "$source" ]; then move=false; fi; source=$arg ;;
    *) move=false ;;
  esac
done
"$compile" || exec "$real" "$@"
if ! "$move" || [ -z "$source" ]; then exec ccache "$real" "$@"; fi

if messages=$(cd "${source%/*}" && CCACHE_BASEDIR=${TMPDIR:-/tmp} ccache "$real" "$@" 2>&1); then
  if [ -n "$messages" ]; then printf '%s\n' "$messages" >&2; fi
  exit 0
fi
# Repeat a failed compile directly, so that its status and messages are exactly the compiler's own.
exec "$real" "$@"
