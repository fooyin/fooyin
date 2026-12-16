#!/bin/bash -eux

source ci/setup.sh

echo 'debconf debconf/frontend select Noninteractive' | $SUDO debconf-set-selections

$SUDO apt-get update -qq
$SUDO apt-get install -y \
        g++ \
        git \
        ccache \
        zstd \
        bison \
        flex \
        cmake \
        pkg-config \
        ninja-build \
        debhelper \
        lsb-release \
        libicu-dev \
        libglm-dev \
        libglu1-mesa-dev \
        libx11-dev \
        libx11-xcb-dev \
        libxcb1-dev \
        libxkbcommon-dev \
        dpkg-dev \
        dh-make \
        zlib1g-dev \
        libasound2-dev \
        libjack-jackd2-dev \
        libpipewire-0.3-dev \
        libpulse-dev \
        libsdl2-dev \
        qt6-base-dev \
        qtkeychain-qt6-dev \
        libqt6sql6-sqlite \
        libqt6opengl6-dev \
        libqt6svg6-dev \
        qt6-tools-dev \
        qt6-tools-dev-tools \
        qt6-l10n-tools \
        libavcodec-dev \
        libavfilter-dev \
        libavformat-dev \
        libavutil-dev \
        libswresample-dev \
        libopenmpt-dev \
        libgme-dev \
        libarchive-dev \
        libflac-dev \
        libmpg123-dev \
        libopusfile-dev \
        libvorbis-dev \
        libsndfile1-dev \
        libebur128-dev \
        libcdio-dev \
        libcdio-paranoia-dev \
        libsoundtouch-dev \
        libsoxr-dev \
        libgtest-dev

CODENAME=$(lsb_release -sc)

case "$CODENAME" in
  bookworm|noble)
    $SUDO apt-get install -y libtag1-dev
    ;;
  *)
    $SUDO apt-get install -y libtag-dev
    ;;
esac

case "$CODENAME" in
bookworm)
    ;;
*)
    $SUDO apt-get install -y qcoro-qt6-dev
    ;;
esac
