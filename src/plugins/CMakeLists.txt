include(FooyinPluginSelection)

set(FOOYIN_KNOWN_PLUGINS
    alsa
    cdda
    discord
    equaliser
    fileops
    flac
    gme
    globalhotkeys
    jack
    jellyfin
    libarchive
    lyrics
    mediacontrol
    mpris
    mpg123
    notify
    opus
    oscilloscope
    nowplaying
    openmpt
    pipewire
    pulseaudio
    quicktagger
    projectm
    rawaudio
    radiobrowser
    runservices
    rgscanner
    scrobbler
    sdl
    sleepinhibitor
    sndfile
    spectrum
    soundtouch
    subsonic
    spectrogram
    soxresampler
    tageditor
    thumbnailtoolbar
    vorbis
    vumeter
    wasapi
    wavebar
)

set(FOOYIN_DEFAULT_PLUGINS
    discord
    equaliser
    fileops
    flac
    gme
    globalhotkeys
    jellyfin
    libarchive
    lyrics
    mpg123
    opus
    oscilloscope
    openmpt
    pipewire
    quicktagger
    projectm
    rawaudio
    radiobrowser
    runservices
    rgscanner
    scrobbler
    sdl
    sleepinhibitor
    sndfile
    spectrogram
    spectrum
    soundtouch
    subsonic
    soxresampler
    tageditor
    vorbis
    vumeter
    wavebar
)

if(BUILD_ALSA)
    list(APPEND FOOYIN_DEFAULT_PLUGINS alsa)
endif()

if(UNIX AND NOT APPLE)
    list(
        APPEND FOOYIN_DEFAULT_PLUGINS
        cdda
        jack
        mpris
        notify
        pulseaudio
    )
endif()

if(WIN32)
    list(APPEND FOOYIN_DEFAULT_PLUGINS cdda wasapi mediacontrol thumbnailtoolbar)
endif()

if(APPLE)
    list(APPEND FOOYIN_DEFAULT_PLUGINS nowplaying)
endif()

fooyin_resolve_plugin_selection(
    OUT_VAR FOOYIN_RESOLVED_PLUGINS
    SELECTION "${PLUGIN_SELECTION}"
    KNOWN ${FOOYIN_KNOWN_PLUGINS}
    DEFAULT ${FOOYIN_DEFAULT_PLUGINS}
)

if(BUILD_ALSA)
    fooyin_add_selected_plugin(alsa)
elseif("alsa" IN_LIST FOOYIN_RESOLVED_PLUGINS)
    message(STATUS "BUILD_ALSA=OFF; skipping alsa plugin.")
endif()

if(WIN32 OR (UNIX AND NOT APPLE))
    fooyin_add_selected_plugin(cdda)
elseif("cdda" IN_LIST FOOYIN_RESOLVED_PLUGINS)
    message(STATUS "cdda plugin is only available on Windows and Unix platforms other than macOS; skipping.")
endif()

if(UNIX AND NOT APPLE)
    fooyin_add_selected_plugin(jack)
    fooyin_add_selected_plugin(mpris)
    fooyin_add_selected_plugin(notify)
else()
    if("jack" IN_LIST FOOYIN_RESOLVED_PLUGINS)
        message(STATUS "jack plugin is only available on Unix platforms other than macOS; skipping.")
    endif()
    if("mpris" IN_LIST FOOYIN_RESOLVED_PLUGINS)
        message(STATUS "mpris plugin is only available on Unix platforms other than macOS; skipping.")
    endif()
    if("notify" IN_LIST FOOYIN_RESOLVED_PLUGINS)
        message(STATUS "notify plugin is only available on Unix platforms other than macOS; skipping.")
    endif()
endif()

fooyin_add_selected_plugin(discord)
fooyin_add_selected_plugin(equaliser)
fooyin_add_selected_plugin(fileops)
fooyin_add_selected_plugin(flac)
fooyin_add_selected_plugin(gme)
fooyin_add_selected_plugin(globalhotkeys)
fooyin_add_selected_plugin(jellyfin)
fooyin_add_selected_plugin(libarchive)
fooyin_add_selected_plugin(lyrics)
fooyin_add_selected_plugin(mpg123)
fooyin_add_selected_plugin(opus)
fooyin_add_selected_plugin(oscilloscope)
fooyin_add_selected_plugin(openmpt)
fooyin_add_selected_plugin(pipewire)
fooyin_add_selected_plugin(pulseaudio)
fooyin_add_selected_plugin(quicktagger)
fooyin_add_selected_plugin(projectm)
fooyin_add_selected_plugin(rawaudio)
fooyin_add_selected_plugin(radiobrowser)
fooyin_add_selected_plugin(runservices)
fooyin_add_selected_plugin(rgscanner)
fooyin_add_selected_plugin(scrobbler)
fooyin_add_selected_plugin(sdl)
fooyin_add_selected_plugin(sleepinhibitor)
fooyin_add_selected_plugin(sndfile)
fooyin_add_selected_plugin(spectrum)
fooyin_add_selected_plugin(spectrogram)
fooyin_add_selected_plugin(subsonic)
fooyin_add_selected_plugin(soundtouch)
fooyin_add_selected_plugin(soxresampler)
fooyin_add_selected_plugin(tageditor)
fooyin_add_selected_plugin(vorbis)
fooyin_add_selected_plugin(vumeter)
fooyin_add_selected_plugin(wavebar)

if(WIN32)
    fooyin_add_selected_plugin(wasapi)
    fooyin_add_selected_plugin(mediacontrol)
    fooyin_add_selected_plugin(thumbnailtoolbar)
else()
    if("wasapi" IN_LIST FOOYIN_RESOLVED_PLUGINS)
        message(STATUS "wasapi plugin is only available on Windows; skipping.")
    endif()
    if("mediacontrol" IN_LIST FOOYIN_RESOLVED_PLUGINS)
        message(STATUS "mediacontrol plugin is only available on Windows; skipping.")
    endif()
    if("thumbnailtoolbar" IN_LIST FOOYIN_RESOLVED_PLUGINS)
        message(STATUS "thumbnailtoolbar plugin is only available on Windows; skipping.")
    endif()
endif()

if(APPLE)
    fooyin_add_selected_plugin(nowplaying)
else()
    if("nowplaying" IN_LIST FOOYIN_RESOLVED_PLUGINS)
        message(STATUS "nowplaying plugin is only available on macOS; skipping.")
    endif()
endif()
