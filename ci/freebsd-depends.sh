#!/bin/sh

set -eu

exec </dev/null

sudo pkg -o ASSUME_ALWAYS_YES=yes update
sudo pkg upgrade -y
sudo pkg install -y \
     git \
     bison \
     flex \
     ccache \
     cmake-core \
     pkgconf \
     ninja \
     glm \
     libgme \
     libvgm \
     vulkan-headers \
     alsa-lib \
     jackit \
     qt6-tools \
     qtkeychain-qt6 \
     qcoro-qt6 \
     ffmpeg \
     flac \
     mpg123 \
     opusfile \
     libvorbis \
     taglib \
     kdsingleapplication \
     pipewire-spa-oss \
     pulseaudio \
     sdl2 \
     libopenmpt \
     libarchive \
     ebur128 \
     libcdio \
     libcdio-paranoia \
     soundtouch \
     libsoxr \
     googletest
