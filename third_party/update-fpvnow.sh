#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Takes the decoder and the hop follower from a checkout of fpvNOW: update-fpvnow.sh CHECKOUT. Then README.md's commit, and the tests.
set -eu
[ $# = 1 ] || { sed -n '3s/^# //p' "$0"; exit 2; }
f=$(cd "$1" && pwd)
cd "$(dirname "$0")/fpvnow"
for p in src/elrs_follow.cpp src/elrs_follow.h third_party/wsdr-studio/elrs.cpp third_party/wsdr-studio/elrs.h third_party/wsdr-studio/dsp.h tests/elrs_burst.h tests/elrs_follow_test.cpp; do
	cp "$f/$p" "$p"
done
git -C "$f" diff --quiet HEAD || echo "careful: that checkout has changes that are not committed"
echo "fpvNOW $(git -C "$f" rev-parse HEAD)"
