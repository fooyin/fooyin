set(SOURCES
    #[[gersemi: sort]] #
    ${CMAKE_SOURCE_DIR}/include/utils/actions/actioncontainer.h
    ${CMAKE_SOURCE_DIR}/include/utils/actions/actionmanager.h
    ${CMAKE_SOURCE_DIR}/include/utils/actions/command.h
    ${CMAKE_SOURCE_DIR}/include/utils/actions/proxyaction.h
    ${CMAKE_SOURCE_DIR}/include/utils/actions/widgetcontext.h
    ${CMAKE_SOURCE_DIR}/include/utils/async.h
    ${CMAKE_SOURCE_DIR}/include/utils/audioutils.h
    ${CMAKE_SOURCE_DIR}/include/utils/compatutils.h
    ${CMAKE_SOURCE_DIR}/include/utils/containers.h
    ${CMAKE_SOURCE_DIR}/include/utils/crypto.h
    ${CMAKE_SOURCE_DIR}/include/utils/database/dbconnection.h
    ${CMAKE_SOURCE_DIR}/include/utils/database/dbconnectionhandler.h
    ${CMAKE_SOURCE_DIR}/include/utils/database/dbconnectionpool.h
    ${CMAKE_SOURCE_DIR}/include/utils/database/dbconnectionprovider.h
    ${CMAKE_SOURCE_DIR}/include/utils/database/dbexecutor.h
    ${CMAKE_SOURCE_DIR}/include/utils/database/dbmodule.h
    ${CMAKE_SOURCE_DIR}/include/utils/database/dbquery.h
    ${CMAKE_SOURCE_DIR}/include/utils/database/dbtransaction.h
    ${CMAKE_SOURCE_DIR}/include/utils/datastream.h
    ${CMAKE_SOURCE_DIR}/include/utils/enum.h
    ${CMAKE_SOURCE_DIR}/include/utils/fileutils.h
    ${CMAKE_SOURCE_DIR}/include/utils/fymath.h
    ${CMAKE_SOURCE_DIR}/include/utils/fypaths.h
    ${CMAKE_SOURCE_DIR}/include/utils/heartdelegate.h
    ${CMAKE_SOURCE_DIR}/include/utils/hearteditor.h
    ${CMAKE_SOURCE_DIR}/include/utils/helpers.h
    ${CMAKE_SOURCE_DIR}/include/utils/id.h
    ${CMAKE_SOURCE_DIR}/include/utils/itemregistry.h
    ${CMAKE_SOURCE_DIR}/include/utils/jsonutils.h
    ${CMAKE_SOURCE_DIR}/include/utils/lockfreeringbuffer.h
    ${CMAKE_SOURCE_DIR}/include/utils/logging/messagehandler.h
    ${CMAKE_SOURCE_DIR}/include/utils/lovesymbols.h
    ${CMAKE_SOURCE_DIR}/include/utils/modelutils.h
    ${CMAKE_SOURCE_DIR}/include/utils/ratingsymbols.h
    ${CMAKE_SOURCE_DIR}/include/utils/scopeguard.h
    ${CMAKE_SOURCE_DIR}/include/utils/settings/advancedsettingsregistry.h
    ${CMAKE_SOURCE_DIR}/include/utils/settings/settingsdialogcontroller.h
    ${CMAKE_SOURCE_DIR}/include/utils/settings/settingsentry.h
    ${CMAKE_SOURCE_DIR}/include/utils/settings/settingsmanager.h
    ${CMAKE_SOURCE_DIR}/include/utils/settings/settingspage.h
    ${CMAKE_SOURCE_DIR}/include/utils/sharedqobject.h
    ${CMAKE_SOURCE_DIR}/include/utils/signalthrottler.h
    ${CMAKE_SOURCE_DIR}/include/utils/snapshot.h
    ${CMAKE_SOURCE_DIR}/include/utils/stardelegate.h
    ${CMAKE_SOURCE_DIR}/include/utils/stareditor.h
    ${CMAKE_SOURCE_DIR}/include/utils/starrating.h
    ${CMAKE_SOURCE_DIR}/include/utils/stringcollator.h
    ${CMAKE_SOURCE_DIR}/include/utils/stringutils.h
    ${CMAKE_SOURCE_DIR}/include/utils/tablemodel.h
    ${CMAKE_SOURCE_DIR}/include/utils/threadqueue.h
    ${CMAKE_SOURCE_DIR}/include/utils/timeconstants.h
    ${CMAKE_SOURCE_DIR}/include/utils/timer.h
    ${CMAKE_SOURCE_DIR}/include/utils/tooltipfilter.h
    ${CMAKE_SOURCE_DIR}/include/utils/treeitem.h
    ${CMAKE_SOURCE_DIR}/include/utils/treemodel.h
    ${CMAKE_SOURCE_DIR}/include/utils/treestatusitem.h
    ${CMAKE_SOURCE_DIR}/include/utils/utils.h
    ${CMAKE_SOURCE_DIR}/include/utils/worker.h
    actions/actioncontainer.cpp
    actions/actionmanager.cpp
    actions/command.cpp
    actions/menucontainer.cpp
    actions/menucontainer.h
    actions/proxyaction.cpp
    actions/widgetcontext.cpp
    audioutils.cpp
    crypto.cpp
    database/dbconnection.cpp
    database/dbconnectionhandler.cpp
    database/dbconnectionpool.cpp
    database/dbconnectionprovider.cpp
    database/dbexecutor.cpp
    database/dbquery.cpp
    database/dbtransaction.cpp
    datastream.cpp
    fileutils.cpp
    fypaths.cpp
    heartdelegate.cpp
    hearteditor.cpp
    id.cpp
    itemregistry.cpp
    jsonutils.cpp
    logging/messagehandler.cpp
    modelutils.cpp
    settings/advancedsettingsregistry.cpp
    settings/settingscategory.h
    settings/settingsdialog.cpp
    settings/settingsdialog.h
    settings/settingsdialogcontroller.cpp
    settings/settingsentry.cpp
    settings/settingsmanager.cpp
    settings/settingsmodel.cpp
    settings/settingsmodel.h
    settings/settingspage.cpp
    signalthrottler.cpp
    stardelegate.cpp
    stareditor.cpp
    starrating.cpp
    stringcollator.cpp
    stringutils.cpp
    timer.cpp
    tooltipfilter.cpp
    treemodel.cpp
    utils.cpp
    worker.cpp
)

create_fooyin_library(fooyin_utils EXPORT_NAME Utils SOURCES ${SOURCES})

target_link_libraries(
    fooyin_utils
    PRIVATE #
        ICU::uc
        ICU::i18n
    PUBLIC #
        Qt6::Core
        Qt6::Widgets
        Qt6::Sql
        Qt6::Concurrent
)

if(UNIX AND NOT APPLE)
    find_package(Qt6 COMPONENTS DBus QUIET)
    if(TARGET Qt6::DBus)
        target_link_libraries(fooyin_utils PRIVATE Qt6::DBus)
        target_compile_definitions(fooyin_utils PRIVATE FOOYIN_UTILS_DBUS)
    endif()
endif()

target_include_directories(fooyin_utils PRIVATE ${ICU_INCLUDE_DIRS})
