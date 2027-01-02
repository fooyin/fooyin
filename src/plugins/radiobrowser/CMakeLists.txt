create_fooyin_plugin_internal(
    radiobrowser
    DEPENDS Fooyin::Gui
    SOURCES
        radiobrowserconfigdialog.cpp
        radiobrowserconfigdialog.h
        radiobrowsercontextmenu.h
        radiobrowsercontroller.cpp
        radiobrowsercontroller.h
        radiobrowserdatabase.cpp
        radiobrowserdatabase.h
        radiobrowserdialog.cpp
        radiobrowserdialog.h
        radiobrowsermodel.cpp
        radiobrowsermodel.h
        radiobrowserplugin.cpp
        radiobrowserplugin.h
        radiobrowserservice.cpp
        radiobrowserservice.h
        radiobrowserutils.cpp
        radiobrowserutils.h
        radiobrowserwidget.cpp
        radiobrowserwidget.h
        radiodiscovery.cpp
        radiodiscovery.h
        radioguideconfig.cpp
        radioguideconfig.h
        radioguideconfigdialog.cpp
        radioguideconfigdialog.h
        radioguideconfigmodel.cpp
        radioguideconfigmodel.h
        radioguidemodel.cpp
        radioguidemodel.h
        radioguideview.cpp
        radioguideview.h
        radioguidewidget.cpp
        radioguidewidget.h
        radioiconprovider.cpp
        radioiconprovider.h
        radiosearch.cpp
        radiosearch.h
        radiostation.cpp
        radiostation.h
        radiostationdelegate.cpp
        radiostationdelegate.h
        radiostationdialog.cpp
        radiostationdialog.h
        radiostationimportexportdialog.cpp
        radiostationimportexportdialog.h
        radiostationm3u.cpp
        radiostationm3u.h
        radiostationstore.cpp
        radiostationstore.h
        radiostationview.cpp
        radiostationview.h
        radiostreamresolver.cpp
        radiostreamresolver.h
        radiowidget.h
)

qt_add_resources(
    radiobrowser radiobrowser_layout
    PREFIX "/radiobrowser"
    BASE "${CMAKE_SOURCE_DIR}/data"
    FILES "${CMAKE_SOURCE_DIR}/data/layouts/radio.fyl"
)
