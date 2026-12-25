#!/usr/bin/env bash
# Runs our own BeatTogether server (BeatTogether.UnifiedServer) in Docker for tests with the PS4. Only offer it on the
# home network, and stop it after testing. Logins aren't checked, unless AUTH=true: then the server sends each Steam
# player's ticket and SteamID to BeatSaver (https://api.beatsaver.com/users/verify).
#
#   [AUTH=true] tools/server/run.sh <this PC's LAN address>    start (API on tcp 8989, lobbies on udp 30001-30020)
#   docker logs -f bt-server                       watch
#   docker stop bt-server                          stop (the container is removed)
set -euo pipefail

VERSION=1.1.0
SHA256=b8366cb801bee517e56ce28bd63e1406cbbed31a460ed67cfd4ee696cfa17740
ip="${1:?usage: tools/server/run.sh <LAN address of this PC>}"
project="$(cd "$(dirname "$0")/../.." && pwd)"
dir="$project/build/server-$VERSION"

if [ ! -f "$dir/BeatTogether.UnifiedServer" ]; then
  mkdir -p "$dir"
  curl -fsSL -o "$dir.zip" \
    "https://github.com/BeatTogether/BeatTogether.UnifiedServer/releases/download/$VERSION/linux-x64.zip"
  echo "$SHA256 *$dir.zip" | sha256sum -c -
  unzip -qo "$dir.zip" -d "$dir"
fi
if command -v cygpath >/dev/null 2>&1; then
  dir="$(cygpath -m "$dir")"
  export MSYS_NO_PATHCONV=1
fi

exec docker run -d --rm --name bt-server -v "$dir:/server:ro" \
  -p "$ip:8989:8989/tcp" -p "$ip:30001-30020:30001-30020/udp" \
  -e DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 \
  -e ServerConfiguration__HostEndpoint="$ip" \
  -e ServerConfiguration__AuthenticateClients="${AUTH:-false}" \
  -e ServerConfiguration__AuthedClients__0=Steam \
  -e ServerConfiguration__MaximumSlots=20 \
  -e Serilog__MinimumLevel__Default=Debug \
  ps4-goldhen-build sh -c 'cp -r /server /tmp/s && cd /tmp/s && chmod +x BeatTogether.UnifiedServer && exec ./BeatTogether.UnifiedServer'
