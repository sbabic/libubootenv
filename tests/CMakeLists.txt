# SPDX-FileCopyrightText: 2026 Amarula Solutions, Dario Binacchi <dario.binacchi@amarulasolutions.com>
#
# SPDX-License-Identifier:     LGPL-2.1-or-later

if(NO_YML_SUPPORT)
  message(FATAL_ERROR "The tests need the YAML support")
endif(NO_YML_SUPPORT)

find_path(CMOCKA_INCLUDE_DIR cmocka.h)
find_library(CMOCKA_LIBRARY cmocka)
if(NOT CMOCKA_INCLUDE_DIR OR NOT CMOCKA_LIBRARY)
  message(FATAL_ERROR "cmocka is required to build the tests")
endif()

include_directories(${CMOCKA_INCLUDE_DIR})

add_executable(test_fwu_mdata test_fwu_mdata.c)
target_link_libraries(test_fwu_mdata ubootenv z ${CMOCKA_LIBRARY})
add_test(NAME fwu_mdata COMMAND test_fwu_mdata)
