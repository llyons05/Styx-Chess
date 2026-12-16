#!/bin/bash

set -e
cd "$(dirname "$0")/../engines"

ENGINE="${1:-styx_latest-linux}"

test_str="uci
setoption name Hash value 5
isready
ucinewgame
position startpos
isready
go movetime 1000"

{
    printf '%s\n' "$test_str"
    sleep 10
    printf 'quit\n'
} | ./"$ENGINE"