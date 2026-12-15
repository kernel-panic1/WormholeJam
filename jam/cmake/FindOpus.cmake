# AOO asks for Opus by `find_package(Opus)` when it is not to build its own
# copy (`AOO_LOCAL_OPUS` off). The Jam Plugin fetches Opus itself
# (plugin/CMakeLists.txt) before AOO, so the one Opus the plugin links is the
# one it pinned - the listeners' stream encodes with it too, AOO or not.
# This file, first on the module path, answers AOO with that target.
if(TARGET Opus::opus)
  set(Opus_FOUND TRUE)
  set(OPUS_FOUND TRUE)
else()
  set(Opus_FOUND FALSE)
endif()
