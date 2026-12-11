#!/bin/sh
# Host build for the 9P DOM reference implementation.
set -e
cd "$(dirname "$0")"
p9=../9p
out=../../build/dom
mkdir -p "$out"
cc -O1 -Wall -Wextra -o "$out/domtest" dom.c css.c html.c domtest.c
cc -O1 -Wall -Wextra -pthread -I"$p9/libixp" -o "$out/domserve" \
	dom.c css.c html.c domserve.c "$p9/libixp/message.c" "$p9/libixp/convert.c" -pthread
echo built "$out/domtest" and "$out/domserve"
