#!/bin/sh
# Rebuilds firmware/src/remote_codes.h from Flipper-IRDB, pinned to the commit it was built
# from, so the output matches the file in the repo.
#
#   sh tools/build_codes.sh
set -e
IRDB=677dcea60a8bcfb4071062bbb6bf518768505628      # Lucaslhm/Flipper-IRDB
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

git clone -q --filter=blob:none --no-checkout https://github.com/Lucaslhm/Flipper-IRDB.git "$work/irdb"
git -C "$work/irdb" sparse-checkout set TVs
git -C "$work/irdb" checkout -q "$IRDB"

python3 tools/remote_codes.py "$work/irdb/TVs" > firmware/src/remote_codes.h
