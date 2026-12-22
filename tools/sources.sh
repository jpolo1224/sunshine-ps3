#!/bin/bash
# The PC port at PORT_REF, with its decompilation and mod headers, in ext/.
set -e
git config --global --add safe.directory '*'
git init -q ext/sms-pc-port; cd ext/sms-pc-port
git fetch -q --depth 1 https://github.com/chasem-dev/sms-pc-port "$PORT_REF"; git checkout -q FETCH_HEAD
git submodule update -q --init --depth 1 decomp sdk
