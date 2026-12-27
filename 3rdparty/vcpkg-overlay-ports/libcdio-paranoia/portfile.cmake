vcpkg_check_linkage(ONLY_DYNAMIC_LIBRARY)

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO libcdio/libcdio-paranoia
    REF 34cdfe3d111507fdf6053a2dd856b3d9c66323d1
    SHA512 347871478c2a27bda09adec36e05573c072acfac12d21af5f95647ba332a2002b425362fd6199690979c2554c56d6e0ca0474649bc7893783c775a2f9a59f539
)

# Upstream builds command-line tools unconditionally
vcpkg_replace_string("${SOURCE_PATH}/meson.build" "subdir('src')" "")
vcpkg_replace_string("${SOURCE_PATH}/meson.build" "subdir('doc')" "")

vcpkg_configure_meson(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -Dcxx=false
        -Dexamples=false
        -Dtests=false
)
vcpkg_install_meson()
vcpkg_fixup_pkgconfig()
vcpkg_copy_pdbs()
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/COPYING")
