#!/bin/bash -eux

source ci/setup.sh

brew untap aws/tap || true

brew update
brew install \
    bison \
    flex \
    cmake \
    ccache \
    ninja \
    glm \
    qt \
    qtkeychain \
    taglib \
    ffmpeg \
    flac \
    mpg123 \
    opusfile \
    libvorbis \
    icu4c@78 \
    sdl2 \
    libopenmpt \
    game-music-emu \
    libarchive \
    libsndfile \
    libebur128 \
    sound-touch \
    libsoxr \
    llvm
