qt_add_executable(videoapp WIN32 main.cpp)
target_link_libraries(videoapp PRIVATE vacore vamedia varender Qt6::Widgets Qt6::OpenGLWidgets Qt6::Network Qt6::Multimedia Qt6::Concurrent)
