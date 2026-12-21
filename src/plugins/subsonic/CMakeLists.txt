create_fooyin_plugin_internal(
    subsonic
    DEPENDS Fooyin::Gui
    SOURCES
        subsonicclient.cpp
        subsonicclient.h
        subsonicconnectiondialog.cpp
        subsonicconnectiondialog.h
        subsonicplugin.cpp
        subsonicplugin.h
        subsonicscan.cpp
        subsonicscan.h
        subsonicsetupdialog.cpp
        subsonicsetupdialog.h
        subsonicsource.cpp
        subsonicsource.h
)
