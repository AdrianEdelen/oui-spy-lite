# Run at install (linux/CMakeLists.txt): version.json's app_name, which the desktop's
# notifications show as the sender (flutter_local_notifications_linux reads it beside the
# executable), becomes the app's own name. Nothing else in the app reads it: GeoClue is told the
# app's id (lib/data/linux_location.dart).
set(version_json "${CMAKE_INSTALL_PREFIX}/data/flutter_assets/version.json")
if(EXISTS "${version_json}")
  file(READ "${version_json}" version)
  string(REGEX REPLACE "\"app_name\" *: *\"[^\"]*\"" "\"app_name\":\"OUI SPY\"" version "${version}")
  file(WRITE "${version_json}" "${version}")
endif()
