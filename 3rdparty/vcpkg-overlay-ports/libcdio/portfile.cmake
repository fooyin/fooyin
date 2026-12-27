vcpkg_check_linkage(ONLY_DYNAMIC_LIBRARY)

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO libcdio/libcdio-C
    REF df3f8427583f5cc76e54aa471bb81b7dac6238f5
    SHA512 29e3b037a51537419317321330e88ee0a6e7102d5aafecc0362609a69a35f94d4b70733b1e7e29efedcfa09e773ad39ba488d54327e935be192c8efcffe2e580
)

# Upstream builds command-line tools unconditionally
vcpkg_replace_string("${SOURCE_PATH}/meson.build" "subdir('src')" "")

vcpkg_configure_meson(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -Dcxx=false
        -Dexamples=false
        -Dtests=false
        -Dcddb=disabled
        -Dcdda-player=disabled
        -Dman=disabled
        -Dinfo=disabled
)
vcpkg_install_meson()
vcpkg_fixup_pkgconfig()
vcpkg_copy_pdbs()
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/COPYING")
