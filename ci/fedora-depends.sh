#!/bin/sh -eux

dnf -y update
dnf -y upgrade
dnf -y install --skip-broken \
     @development-tools \
     lsb_release \
     rpmdevtools \
     tar \
     desktop-file-utils \
     ccache \
     zstd \
     bison \
     flex \
     cmake \
     ninja-build \
     glib2-devel \
     glm-devel \
     libicu-devel \
     libxkbcommon-x11-devel \
     libxkbcommon-devel \
     zlib-ng-compat-devel \
     alsa-lib-devel \
     jack-audio-connection-kit-devel \
     qt6-qtbase-devel \
     qt6-qtsvg-devel \
     qt6-qttools-devel \
     qtkeychain-qt6-devel \
     qcoro-qt6-devel \
     libavcodec-free-devel \
     libavfilter-free-devel \
     libavformat-free-devel \
     libavutil-free-devel \
     libswresample-free-devel \
     taglib-devel \
     kdsingleapplication-qt6-devel \
     pipewire-devel \
     pulseaudio-libs-devel \
     SDL2-devel \
     libopenmpt-devel \
     game-music-emu-devel \
     libarchive-devel \
     flac-devel \
     mpg123-devel \
     opusfile-devel \
     libvorbis-devel \
     libsndfile-devel \
     libebur128-devel \
     libcdio-devel \
     libcdio-paranoia-devel \
     soundtouch-devel \
     soxr-devel \
     gtest-devel
