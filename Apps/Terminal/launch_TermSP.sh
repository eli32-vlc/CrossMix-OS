#!/bin/bash

progdir=$(dirname "$0")

[ $# -eq 0 ] && FLAGS="-k"

"$progdir/Terminal" $FLAGS "$@"
