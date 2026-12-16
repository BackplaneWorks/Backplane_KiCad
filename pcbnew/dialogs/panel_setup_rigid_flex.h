/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <wx/arrstr.h>
#include <vector>
#include <board_structure.h>
#include <widgets/resettable_panel.h>

class BOARD;
class PCB_EDIT_FRAME;
class STD_BITMAP_BUTTON;
class WX_GRID;
class wxButton;
class wxBookCtrlEvent;
class wxGridEvent;
class wxNotebook;
class wxPanel;
class wxStaticText;

/**
 * Legacy presentation record retained for external callers / adapters.
 * Internally PANEL_SETUP_RIGID_FLEX treats m_stagedStructure as the single
 * source of truth so display summaries never overwrite physical model data.
 */
struct RIGID_FLEX_UI_RECORD
{
    wxString name;
    wxString type;
    wxString stack;
    wxString geometry;
    wxString details;
    wxString extra;
};

class PANEL_SETUP_RIGID_FLEX : public RESETTABLE_PANEL
{
public:
    PANEL_SETUP_RIGID_FLEX( wxWindow* aParent, PCB_EDIT_FRAME* aFrame );

    void LoadRecords( const std::vector<RIGID_FLEX_UI_RECORD>& aRegions,
                      const std::vector<RIGID_FLEX_UI_RECORD>& aStacks,
                      const std::vector<RIGID_FLEX_UI_RECORD>& aStiffeners,
                      const std::vector<RIGID_FLEX_UI_RECORD>& aCoverlays,
                      const std::vector<RIGID_FLEX_UI_RECORD>& aBends );

    void GetRecords( std::vector<RIGID_FLEX_UI_RECORD>& aRegions,
                     std::vector<RIGID_FLEX_UI_RECORD>& aStacks,
                     std::vector<RIGID_FLEX_UI_RECORD>& aStiffeners,
                     std::vector<RIGID_FLEX_UI_RECORD>& aCoverlays,
                     std::vector<RIGID_FLEX_UI_RECORD>& aBends ) const;

    bool Validate( wxString* aError = nullptr ) const;
    bool TransferDataFromWindow() override;

    void ResetPanel() override;
    wxString GetResetTooltip() const override;

    // Commit the staged structure after the containing Board Setup dialog has
    // accepted the complete set of pages. TransferDataFromWindow() only stages
    // values so navigating between pages and pressing Cancel is safe.
    bool ApplyChanges();

    const BOARD_STRUCTURE& GetStagedStructure() const { return m_stagedStructure; }

private:
    enum PAGE_IDX
    {
        PAGE_REGIONS = 0,
        PAGE_STACKS,
        PAGE_STIFFENERS,
        PAGE_COVERLAYS,
        PAGE_BENDS
    };

    void buildRecordPage( wxNotebook* aBook, const wxString& aTitle, WX_GRID*& aGrid,
                          const wxArrayString& aColumns );
    void syncGridsFromStructure();
    void syncRecordsFromStructure();
    void updateActionButtons();
    void onPageChanged( wxBookCtrlEvent& aEvent );
    void onAdd( wxCommandEvent& aEvent );
    void onDelete( wxCommandEvent& aEvent );
    void onEditSelected( wxCommandEvent& aEvent );
    void onCellChanged( wxGridEvent& aEvent );
    void onCellDClick( wxGridEvent& aEvent );
    void editSelectedStackLayers();
    void editSelectedFeature();
    void markChanged();
    void onPreviewPaint( wxPaintEvent& aEvent );

    WX_GRID* currentGrid() const;
    bool     validateStructure( wxString* aError, WX_GRID** aErrorGrid = nullptr,
                                int* aErrorRow = nullptr, int* aErrorCol = nullptr ) const;

    PCB_EDIT_FRAME*                   m_frame;
    BOARD*                            m_board;
    wxNotebook*                       m_book;
    WX_GRID*                          m_regions;
    WX_GRID*                          m_stacks;
    WX_GRID*                          m_stiffeners;
    WX_GRID*                          m_coverlays;
    WX_GRID*                          m_bends;
    STD_BITMAP_BUTTON*                m_btnAdd;
    STD_BITMAP_BUTTON*                m_btnDelete;
    STD_BITMAP_BUTTON*                m_btnEdit;
    wxButton*                         m_btnStackLayers;
    wxStaticText*                     m_validation;
    wxPanel*                          m_preview;
    BOARD_STRUCTURE                   m_stagedStructure;
    bool                              m_syncing;
    std::vector<RIGID_FLEX_UI_RECORD> m_regionData;
    std::vector<RIGID_FLEX_UI_RECORD> m_stackData;
    std::vector<RIGID_FLEX_UI_RECORD> m_stiffenerData;
    std::vector<RIGID_FLEX_UI_RECORD> m_coverlayData;
    std::vector<RIGID_FLEX_UI_RECORD> m_bendData;
};
