#!/bin/sh
#
# Bootstrap Autotools build system.
# Supports out-of-source builds.

set -e

srcdir="$(cd "$(dirname "$0")" && pwd)"
builddir="$(pwd)"

echo "Source directory: $srcdir"
echo "Build directory:  $builddir"

cd "$srcdir"

autoreconf --force \
           --install \
           --verbose \
           -I m4 \
           -I config

if [ -n "$NOCONFIGURE" ]; then
    echo "WARNING: NOCONFIGURE is set; skipping configure step"
    echo "Run '$srcdir/configure' manually to continue"
else
    if [ "$builddir" != "$srcdir" ]; then
        cd "$builddir"
    fi

    "$srcdir/configure" "$@"
fi
