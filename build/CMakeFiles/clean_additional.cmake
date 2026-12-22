# Additional clean files
cmake_minimum_required(VERSION 3.16)

if("${CONFIG}" STREQUAL "" OR "${CONFIG}" STREQUAL "Release")
  file(REMOVE_RECURSE
  "src/app/CMakeFiles/videoapp_autogen.dir/AutogenUsed.txt"
  "src/app/CMakeFiles/videoapp_autogen.dir/ParseCache.txt"
  "src/app/videoapp_autogen"
  "src/cli/CMakeFiles/videoapp-cli_autogen.dir/AutogenUsed.txt"
  "src/cli/CMakeFiles/videoapp-cli_autogen.dir/ParseCache.txt"
  "src/cli/videoapp-cli_autogen"
  "src/core/CMakeFiles/vacore_autogen.dir/AutogenUsed.txt"
  "src/core/CMakeFiles/vacore_autogen.dir/ParseCache.txt"
  "src/core/vacore_autogen"
  "src/engine/CMakeFiles/vaengine_autogen.dir/AutogenUsed.txt"
  "src/engine/CMakeFiles/vaengine_autogen.dir/ParseCache.txt"
  "src/engine/vaengine_autogen"
  "src/media/CMakeFiles/vamedia_autogen.dir/AutogenUsed.txt"
  "src/media/CMakeFiles/vamedia_autogen.dir/ParseCache.txt"
  "src/media/vamedia_autogen"
  "src/render/CMakeFiles/varender_autogen.dir/AutogenUsed.txt"
  "src/render/CMakeFiles/varender_autogen.dir/ParseCache.txt"
  "src/render/varender_autogen"
  "tests/CMakeFiles/imu_probe_autogen.dir/AutogenUsed.txt"
  "tests/CMakeFiles/imu_probe_autogen.dir/ParseCache.txt"
  "tests/CMakeFiles/test_core_autogen.dir/AutogenUsed.txt"
  "tests/CMakeFiles/test_core_autogen.dir/ParseCache.txt"
  "tests/CMakeFiles/test_media_autogen.dir/AutogenUsed.txt"
  "tests/CMakeFiles/test_media_autogen.dir/ParseCache.txt"
  "tests/CMakeFiles/test_render_autogen.dir/AutogenUsed.txt"
  "tests/CMakeFiles/test_render_autogen.dir/ParseCache.txt"
  "tests/imu_probe_autogen"
  "tests/test_core_autogen"
  "tests/test_media_autogen"
  "tests/test_render_autogen"
  )
endif()
