// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <functional>
#include <layer_ids.h>
#include <math/vector2d.h>
#include <wx/string.h>

class BOARD;
class BOARD_ITEM;

// The native DRC and IPC use the same checks. IPC never inserts board markers.
using STRUCTURE_REPORTER = std::function<void( int, const wxString&, const VECTOR2I&,
                                               BOARD_ITEM*, BOARD_ITEM*, PCB_LAYER_ID )>;
void CheckBoardStructure( BOARD* aBoard, const STRUCTURE_REPORTER& aReport );
