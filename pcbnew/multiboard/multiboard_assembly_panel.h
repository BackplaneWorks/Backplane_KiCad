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

#ifndef MULTIBOARD_ASSEMBLY_PANEL_H
#define MULTIBOARD_ASSEMBLY_PANEL_H

#include "multiboard_render.h"

#include <wx/panel.h>

#include <functional>
#include <set>

class wxButton;
class wxCheckBox;
class wxChoice;
class wxListCtrl;
class wxListEvent;
class wxSpinCtrlDouble;
class wxStaticText;


/// Interactive view of the mated assembly: orbit (left drag), pan (right/middle drag), zoom (wheel).
class MB_3D_VIEW : public wxPanel
{
public:
    MB_3D_VIEW( wxWindow* aParent );

    void SetScene( std::vector<MB_RENDER_ITEM> aItems, std::vector<MB_RENDER_OVERLAY> aOverlays,
                   std::vector<std::pair<wxString, std::array<double, 3>>> aLabels );
    void Fit();
    void SetView( double aYaw, double aPitch );
    MB_CAMERA& Camera() { return m_camera; }

private:
    void onPaint( wxPaintEvent& aEvent );
    void onMouse( wxMouseEvent& aEvent );
    void onWheel( wxMouseEvent& aEvent );
    void onIdle( wxIdleEvent& aEvent );

    void render( int aSupersample );

    std::vector<MB_RENDER_ITEM>                             m_items;
    std::vector<MB_RENDER_OVERLAY>                          m_overlays;
    std::vector<std::pair<wxString, std::array<double, 3>>> m_labels;
    MB_CAMERA   m_camera;
    MB_RENDERER m_renderer;
    wxBitmap    m_bitmap;
    bool        m_dirty = true;
    bool        m_needsHiQuality = false;
    bool        m_orbiting = false;
    bool        m_panning = false;
    wxPoint     m_last;
};


/**
 * The 3D Assembly workspace: the view plus the board list, connector mate controls (standoff,
 * offset, rotation, flip), explicit placement for unmated boards, the interference list and STEP
 * export.
 */
class MB_ASSEMBLY_PANEL : public wxPanel
{
public:
    MB_ASSEMBLY_PANEL( wxWindow* aParent );

    void SetDesign( MB_SYSTEM* aSystem, MB_ASSEMBLY* aAssembly, const MB_LIVE* aLive,
                    MB_GEOMETRY_CACHE* aCache );

    /// Re-solve mates, reload geometry, re-run the interference check and redraw.
    void Rebuild( bool aCheckInterference = true );

    const std::vector<MB_INTERFERENCE>& Interference() const { return m_hits; }
    const MB_RESOLVED_ASSEMBLY&         Resolved() const { return m_resolved; }

    void ExportStep();

    std::function<void()>                   OnModified;
    std::function<void( const wxString& )>  OnStatus;

private:
    void fillBoards();
    void fillMateControls();
    void fillInterference();
    void updateScene();

    void onBoardSelected( wxListEvent& aEvent );
    void onBoardChecked( wxListEvent& aEvent );
    void onApplyMate( wxCommandEvent& aEvent );
    void onRemoveMate( wxCommandEvent& aEvent );
    void onApplyPlacement( wxCommandEvent& aEvent );
    void onHitSelected( wxListEvent& aEvent );

    std::string selectedBoard() const;

    MB_SYSTEM*                   m_system = nullptr;
    MB_ASSEMBLY*                 m_assembly = nullptr;
    const MB_LIVE*               m_live = nullptr;
    MB_GEOMETRY_CACHE*           m_cache = nullptr;
    MB_RESOLVED_ASSEMBLY         m_resolved;
    std::vector<MB_INTERFERENCE> m_hits;
    int                          m_selectedHit = -1;

    MB_3D_VIEW*        m_view = nullptr;
    wxListCtrl*        m_boards = nullptr;
    wxStaticText*      m_mateTitle = nullptr;
    wxChoice*          m_fixed = nullptr;
    wxChoice*          m_moving = nullptr;
    wxSpinCtrlDouble*  m_standoff = nullptr;
    wxSpinCtrlDouble*  m_offsetX = nullptr;
    wxSpinCtrlDouble*  m_offsetY = nullptr;
    wxChoice*          m_rotate = nullptr;
    wxCheckBox*        m_flip = nullptr;
    wxSpinCtrlDouble*  m_place[6] = {};
    wxListCtrl*        m_hitList = nullptr;
    wxStaticText*      m_hitSummary = nullptr;

    std::vector<std::pair<std::string, std::string>> m_fixedChoices;
};

#endif // MULTIBOARD_ASSEMBLY_PANEL_H
