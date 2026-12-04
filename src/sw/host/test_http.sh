#!/bin/sh
# the host test of http.c and sha256.c (host/test_http.c) against the files of a mirror directory:
# index.txt and some of its .kg (e.g. curl them from http://karabas.uk/dl/cores/)
set -e
cd "$(dirname "$0")/.."
mkdir -p host/out
gcc -O2 -DHOST -Wall -I. -Ilib -o host/out/test_http host/test_http.c host/fake_mirror.c http.c sha256.c esp.c lib/esp_at_parse.c
./host/out/test_http "$1"
