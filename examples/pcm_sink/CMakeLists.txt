cmake_minimum_required(VERSION 3.22)
set(IDF_TARGET esp32s3)
# In an existing project, copying ltvox into components/ replaces this line.
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../components/ltvox")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(ltvox_pcm_sink)
