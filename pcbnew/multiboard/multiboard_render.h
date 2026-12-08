/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, you may find one here:
 * http://www.gnu.org/licenses/gpl-3.0.html
 */

/**
 * @file multiboard_render.h
 *
 * CPU renderer for the multi-board 3D assembly: perspective z-buffer rasterisation of the
 * tessellated child-board solids with per-pixel two-light Blinn-Phong shading, supersampled
 * anti-aliasing and depth-edge outlines.  It needs no OpenGL context, so the same code draws the
 * interactive assembly view and headless `kicad-cli multiboard render` images identically.
 */

#ifndef MULTIBOARD_RENDER_H
#define MULTIBOARD_RENDER_H

#include "multiboard_assembly.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>


struct MB_CAMERA
{
    double                yaw_deg = -50.0;    ///< Around +Z, from +X
    double                pitch_deg = 28.0;   ///< Elevation above the XY plane
    double                distance = 200.0;
    double                fov_deg = 30.0;
    std::array<double, 3> target{ 0, 0, 0 };

    /// Aim at the centre of a bounding box and back off until it fits the view.
    void Fit( const std::array<double, 3>& aMin, const std::array<double, 3>& aMax );
};


struct MB_RENDER_ITEM
{
    const MB_PART*         part = nullptr;
    gp_Trsf                transform;
    std::array<uint8_t, 3> tint{ 0, 0, 0 };
    float                  tint_amount = 0.0f;   ///< 0 = model colours, 1 = flat tint
};


/// A solid drawn on top of the scene (interference volumes), always visible.
struct MB_RENDER_OVERLAY
{
    std::vector<MB_MESH_VERTEX> triangles;
    std::array<uint8_t, 3>      color{ 230, 30, 30 };
};


class MB_RENDERER
{
public:
    /// Render to an RGB buffer of aWidth * aHeight * 3 bytes.
    std::vector<uint8_t> Render( int aWidth, int aHeight, const std::vector<MB_RENDER_ITEM>& aItems,
                                 const std::vector<MB_RENDER_OVERLAY>& aOverlays,
                                 const MB_CAMERA& aCamera, int aSupersample = 2 ) const;

    /// Screen position of a world point for the given camera and image size.
    static std::optional<std::array<double, 2>> Project( const std::array<double, 3>& aPoint,
                                                         const MB_CAMERA& aCamera, int aWidth,
                                                         int aHeight );
};

/// Tessellate an arbitrary shape (e.g. an interference solid) into an overlay.
MB_RENDER_OVERLAY MbOverlayFromShape( const TopoDS_Shape& aShape, std::array<uint8_t, 3> aColor );

/// Bounding box of render items in world coordinates.
bool MbItemsBounds( const std::vector<MB_RENDER_ITEM>& aItems, std::array<double, 3>& aMin,
                    std::array<double, 3>& aMax );

#endif // MULTIBOARD_RENDER_H
