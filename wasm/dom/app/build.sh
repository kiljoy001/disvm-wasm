#!/bin/sh
# Build domapp.dis with the Inferno limbo. Override LIMBO/MODULE.
set -e
cd "$(dirname "$0")"
LIMBO=${LIMBO:-/home/scott/Repo/limbo-caldav/.ref/infernode-bin/limbo}
MODULE=${MODULE:-/home/scott/Repo/limbo-caldav/.ref/infernode-bin/module}
"$LIMBO" -I "$MODULE" -o domapp.dis domapp.b
echo built domapp.dis
