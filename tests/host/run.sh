#!/usr/bin/env bash
# Host tests, inside the build image. Usage (Git Bash or Linux): tests/host/run.sh
set -euo pipefail
project="$(cd "$(dirname "$0")/../.." && pwd)"
if command -v cygpath >/dev/null 2>&1; then
  project="$(cygpath -m "$project")"
  export MSYS_NO_PATHCONV=1
fi
exec docker run --rm -v "$project:/work:ro" -w /work ps4-goldhen-build sh -c \
  'clang -g -Wall -Wextra -Isrc -Iexternal/CustomMaps/src tests/host/config_test.c src/steam_reply.c \
   src/config.c external/CustomMaps/src/json.c -o /tmp/t && /tmp/t &&
   clang -g -Wall -Wextra -fsanitize=undefined -fsanitize-trap=undefined -Isrc -Iexternal/CustomMaps/src tests/host/mp_beatmap_test.c src/mp_beatmap.c external/CustomMaps/src/json.c \
   -o /tmp/m && /tmp/m'
