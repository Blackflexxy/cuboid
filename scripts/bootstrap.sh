#!/bin/sh
# Fetches pinned dependencies into external/ (not tracked).
set -e
mkdir -p "$(dirname "$0")/../external"
cd "$(dirname "$0")/../external"
[ -d JUCE ] || git clone -q --depth 1 -b 9.0.7 https://github.com/juce-framework/JUCE
[ -d Catch2 ] || git clone -q --depth 1 -b v3.16.1 https://github.com/catchorg/Catch2
