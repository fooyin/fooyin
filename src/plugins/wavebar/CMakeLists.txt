create_fooyin_plugin_internal(
    wavebar
    DEPENDS Fooyin::Gui
    SOURCES
        settings/wavebarsettings.cpp
        settings/wavebarsettings.h
        wavebarcache.cpp
        wavebarcache.h
        wavebarcolours.h
        wavebarconfigwidget.cpp
        wavebarconfigwidget.h
        wavebarconstants.cpp
        wavebarconstants.h
        wavebardatabase.cpp
        wavebardatabase.h
        wavebarplugin.cpp
        wavebarplugin.h
        wavebarwidget.cpp
        wavebarwidget.h
        waveformaccumulator.cpp
        waveformaccumulator.h
        waveformbuilder.cpp
        waveformbuilder.h
        waveformdata.h
        waveformgenerator.cpp
        waveformgenerator.h
        waveformrescaler.cpp
        waveformrescaler.h
        waveseekbar.cpp
        waveseekbar.h
)

qt_add_resources(
    wavebar wavebar_layout
    PREFIX "/wavebar"
    BASE "${CMAKE_SOURCE_DIR}/data"
    FILES "${CMAKE_SOURCE_DIR}/data/layouts/waveform.fyl"
)
