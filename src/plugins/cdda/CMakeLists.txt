find_package(Cdio QUIET)
if(NOT Cdio_FOUND)
    message(STATUS "libcdio and libcdio-paranoia not found; skipping Audio CD plugin.")
    return()
endif()

create_fooyin_plugin_internal(
    cdda
    DEPENDS #
        Fooyin::CorePrivate
        Fooyin::Gui
        Fooyin::GuiPrivate
        Cdio::Cdio
    SOURCES
        accuraterip.cpp
        accuraterip.h
        burnaudiocddialog.cpp
        burnaudiocddialog.h
        burntrackmodel.cpp
        burntrackmodel.h
        burntrackview.cpp
        burntrackview.h
        cdburnimage.cpp
        cdburnimage.h
        cddadecoder.cpp
        cddadecoder.h
        cddadrivemanager.cpp
        cddadrivemanager.h
        cddadrivesettings.cpp
        cddadrivesettings.h
        cddadrivesettingsdialog.cpp
        cddadrivesettingsdialog.h
        cddaplugin.cpp
        cddaplugin.h
        cddapregap.cpp
        cddapregap.h
        cddareader.cpp
        cddareader.h
        cddasectorreader.cpp
        cddasectorreader.h
        cddatoc.cpp
        cddatoc.h
        cddatypes.h
        cddaurl.cpp
        cddaurl.h
        drive/cddrivebackend.cpp
        drive/cddrivebackend.h
        drive/cdrdaowriter.cpp
        drive/cdrdaowriter.h
        drive/cdwriter.cpp
        drive/cdwriter.h
        drive/cdwritermedia.cpp
        drive/cdwritermedia.h
        drive/libcdiodrivebackend.cpp
        drive/libcdiodrivebackend.h
        openaudiocddialog.cpp
        openaudiocddialog.h
        ripaudiocddialog.cpp
        ripaudiocddialog.h
)

fooyin_option(ENABLE_LIBBURN "Enable the optional libburn audio CD writer when available" ON)
if(ENABLE_LIBBURN)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(Libburn QUIET IMPORTED_TARGET libburn-1>=1.2.0)
    endif()
    if(TARGET PkgConfig::Libburn)
        target_link_libraries(cdda PRIVATE PkgConfig::Libburn)
        target_compile_definitions(cdda PRIVATE HAVE_LIBBURN)
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            target_compile_definitions(cdda PRIVATE _FILE_OFFSET_BITS=64)
        endif()
        target_sources(cdda PRIVATE drive/libburnwriter.cpp drive/libburnwriter.h)
    endif()
endif()
