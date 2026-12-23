qt_add_executable(videoapp WIN32
    main.cpp
    mainwindow.cpp mainwindow.h
    theme.cpp theme.h
    viewer.cpp viewer.h
    timeline.cpp timeline.h
    clippanel.cpp clippanel.h
    exportdialog.cpp exportdialog.h
    importer.cpp importer.h
    audioplayer.cpp audioplayer.h
    musicdialog.cpp musicdialog.h
    settingsdialog.cpp settingsdialog.h
    icons.qrc)
if(WIN32)
  target_sources(videoapp PRIVATE videoapp.rc)
endif()
target_include_directories(videoapp PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(videoapp PRIVATE vacore vamedia varender vaengine Qt6::Widgets Qt6::OpenGLWidgets Qt6::Network Qt6::Multimedia Qt6::Concurrent)
