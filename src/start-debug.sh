#!/bin/sh
# Default inspection view; trailing options can select a target or disable it.
DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
exec "$DIR/start.sh" --offline-logging --debug --debug-server-connect \
    --debug-server-logging --denoise-debug focus "$@"
