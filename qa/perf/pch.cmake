# SPDX-License-Identifier: GPL-3.0-or-later
# board.h in the router PCH exports a CANDIDATE macro which shadows the
# local type in pns_pad_entry.cpp. Use that file's normal includes instead.
cmake_language(DEFER CALL set_source_files_properties
    "${CMAKE_SOURCE_DIR}/pcbnew/router/pns_pad_entry.cpp"
    DIRECTORY "${CMAKE_SOURCE_DIR}/pcbnew/router"
    PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
