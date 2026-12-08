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

#ifndef MULTIBOARD_CANVAS_H
#define MULTIBOARD_CANVAS_H

#include "multiboard_erc.h"

#include <wx/panel.h>

#include <functional>
#include <map>

class wxGraphicsContext;


/**
 * The system schematic sheet: board modules drawn as blocks with their board entries as ports,
 * and the connections between entries drawn in a style per connection type.  Modules can be
 * dragged; the wheel zooms about the cursor and the middle (or right) button pans.
 */
class MB_SCHEMATIC_CANVAS : public wxPanel
{
public:
    MB_SCHEMATIC_CANVAS( wxWindow* aParent );

    void SetSystem( MB_SYSTEM* aSystem );
    void SetErc( const std::vector<MB_ERC_ITEM>& aItems );
    void ZoomToFit();

    /// Select a connection (by uuid) or a module (by name); empty clears.
    void SelectConnection( const std::string& aUuid );
    void SelectModule( const std::string& aName );

    std::string SelectedConnection() const { return m_selConnection; }
    std::string SelectedModule() const { return m_selModule; }

    std::function<void()>                   OnModified;        ///< A module was moved
    std::function<void( const std::string& )> OnOpenConnection; ///< Double-click on a connection
    std::function<void()>                   OnSelectionChanged;

private:
    struct PORT
    {
        const MB_MODULE* module = nullptr;
        const MB_ENTRY*  entry = nullptr;
        bool             right = true;   ///< Port on the right edge of the block
        bool             connected = false;
        double           x = 0, y = 0;   ///< Sheet mm, at the block edge
    };

    void onPaint( wxPaintEvent& aEvent );
    void onSize( wxSizeEvent& aEvent );
    void onMouse( wxMouseEvent& aEvent );
    void onWheel( wxMouseEvent& aEvent );

    void layoutPorts();
    void drawSheet( wxGraphicsContext* aGc );
    void drawModule( wxGraphicsContext* aGc, const MB_MODULE& aModule );
    void drawConnection( wxGraphicsContext* aGc, const MB_CONNECTION& aConnection );
    void drawLegend( wxGraphicsContext* aGc );

    double toScreenX( double aMm ) const { return aMm * m_scale + m_offsetX; }
    double toScreenY( double aMm ) const { return aMm * m_scale + m_offsetY; }
    double toSheetX( double aPx ) const { return ( aPx - m_offsetX ) / m_scale; }
    double toSheetY( double aPx ) const { return ( aPx - m_offsetY ) / m_scale; }

    const PORT* findPort( const std::string& aModule, const std::string& aRef ) const;
    std::string hitConnection( double aX, double aY ) const;
    std::string hitModule( double aX, double aY ) const;

    /// Worst ERC severity per connection uuid / module name (absent = clean).
    std::map<std::string, MB_SEVERITY> m_connSeverity;
    std::map<std::string, MB_SEVERITY> m_moduleSeverity;

    MB_SYSTEM*                   m_system = nullptr;
    std::vector<PORT>            m_ports;
    double                       m_scale = 4.0;     ///< pixels per mm
    double                       m_offsetX = 0.0;
    double                       m_offsetY = 0.0;
    std::string                  m_selConnection;
    std::string                  m_selModule;
    wxPoint                      m_lastMouse;
    bool                         m_dragging = false;
    bool                         m_panning = false;
    bool                         m_fitPending = true;
};

#endif // MULTIBOARD_CANVAS_H
