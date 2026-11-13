# SPDX-FileCopyrightText: 2026 Amarula Solutions, Dario Binacchi <dario.binacchi@amarulasolutions.com>
#
# SPDX-License-Identifier:     LGPL-2.1-or-later

find_path(CMOCKA_INCLUDE_DIR cmocka.h)
find_library(CMOCKA_LIBRARY cmocka)
if(NOT CMOCKA_INCLUDE_DIR OR NOT CMOCKA_LIBRARY)
  message(FATAL_ERROR "cmocka is required to build the tests")
endif()

include_directories(${CMOCKA_INCLUDE_DIR})
