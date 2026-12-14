/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <bitmaps.h>
#include <pcb_edit_frame.h>
#include <pcb_painter.h>
#include <board.h>
#include <board_design_settings.h>
#include "panel_setup_teardrops.h"

#include <widgets/ui_common.h>
#include <wx/gbsizer.h>
#include <wx/spinctrl.h>
#include <wx/statbmp.h>
#include <wx/statline.h>


PANEL_SETUP_TEARDROPS::PANEL_SETUP_TEARDROPS( wxWindow* aParentWindow, PCB_EDIT_FRAME* aFrame ) :
        PANEL_SETUP_TEARDROPS_BASE( aParentWindow ),
        m_BrdSettings( &aFrame->GetBoard()->GetDesignSettings() ),
        m_teardropMaxLenRound( aFrame, m_stMaxLen, m_tcTdMaxLen, m_stMaxLenUnits ),
        m_teardropMaxWidthRound( aFrame, m_stMaxWidthLabel, m_tcMaxWidth, m_stMaxWidthUnits ),
        m_teardropMaxLenRect( aFrame, m_stMaxLen1, m_tcTdMaxLen1, m_stMaxLen1Units ),
        m_teardropMaxWidthRect( aFrame, m_stMaxWidth2Label, m_tcMaxWidth1, m_stMaxWidth1Units ),
        m_teardropMaxLenT2T( aFrame, m_stMaxLen2, m_tcTdMaxLen2, m_stMaxLen2Units ),
        m_teardropMaxWidthT2T( aFrame, m_stMaxWidth2Label, m_tcMaxWidth2, m_stMaxWidth2Units )
{
    m_bitmapTeardrop->SetBitmap( KiBitmapBundle( BITMAPS::teardrop_sizes ) );
    m_bitmapTeardrop1->SetBitmap( KiBitmapBundle( BITMAPS::teardrop_rect_sizes ) );
    m_bitmapTeardrop2->SetBitmap( KiBitmapBundle( BITMAPS::teardrop_track_sizes ) );

    m_tracksLabel->SetLabel( _( "Properties for Track-to-Track Teardrops (Neckdowns)" ) );

    buildTJunctionSection( aFrame );
}


void PANEL_SETUP_TEARDROPS::buildTJunctionSection( PCB_EDIT_FRAME* aFrame )
{
    wxStaticText* label = new wxStaticText( this, wxID_ANY, _( "Properties for T-Junction Teardrops" ) );
    m_gridSizer->Add( label, 0, wxTOP | wxRIGHT | wxLEFT, 13 );
    m_gridSizer->Add( new wxStaticLine( this, wxID_ANY ), 0, wxEXPAND | wxTOP | wxBOTTOM, 2 );

    wxBoxSizer* columns = new wxBoxSizer( wxHORIZONTAL );
    wxBoxSizer* leftCol = new wxBoxSizer( wxVERTICAL );

    wxStaticBitmap* bitmap = new wxStaticBitmap( this, wxID_ANY,
                                                 KiBitmapBundle( BITMAPS::teardrop_tjunction_sizes ) );
    leftCol->Add( bitmap, 1, wxALIGN_CENTER_HORIZONTAL | wxRIGHT | wxLEFT, 5 );
    columns->Add( leftCol, 0, wxEXPAND | wxRIGHT, 10 );
    columns->Add( 10, 0, 0, wxEXPAND, 5 );

    wxGridBagSizer* grid = new wxGridBagSizer( 2, 3 );
    grid->SetFlexibleDirection( wxBOTH );
    grid->SetNonFlexibleGrowMode( wxFLEX_GROWMODE_SPECIFIED );
    grid->SetEmptyCellSize( wxSize( 10, 7 ) );

    // "%( w )" with an italic w, as the other sections show it
    auto percentOfW =
            [&]() -> wxBoxSizer*
            {
                wxBoxSizer*   sizer = new wxBoxSizer( wxHORIZONTAL );
                wxStaticText* hint = new wxStaticText( this, wxID_ANY, wxS( "w" ) );

                hint->SetFont( wxFont( wxNORMAL_FONT->GetPointSize(), wxFONTFAMILY_DEFAULT,
                                       wxFONTSTYLE_ITALIC, wxFONTWEIGHT_NORMAL ) );
                sizer->Add( new wxStaticText( this, wxID_ANY, _( "%(" ) ), 0, wxALIGN_CENTER_VERTICAL, 5 );
                sizer->Add( hint, 0, wxALIGN_BOTTOM, 1 );
                sizer->Add( new wxStaticText( this, wxID_ANY, _( " )" ) ), 0, wxALIGN_CENTER_VERTICAL, 5 );
                return sizer;
            };

    auto spin =
            [&]( double aMin, double aMax, double aInitial ) -> wxSpinCtrlDouble*
            {
                wxSpinCtrlDouble* ctrl = new wxSpinCtrlDouble( this, wxID_ANY, wxEmptyString,
                                                               wxDefaultPosition, wxDefaultSize,
                                                               wxSP_ARROW_KEYS, aMin, aMax, aInitial, 10 );
                ctrl->SetDigits( 0 );
                return ctrl;
            };

    // Best length (L): up the stem from the edge of the crossing track
    wxStaticText* lenLabel = new wxStaticText( this, wxID_ANY, _( "Best length (L):" ) );
    lenLabel->SetToolTip( _( "How far the fillet runs up the stem, from the edge of the crossing "
                             "track, as a share of the crossing track width (w)." ) );
    grid->Add( lenLabel, wxGBPosition( 0, 0 ), wxGBSpan( 1, 1 ), wxALIGN_CENTER_VERTICAL, 5 );
    m_spLenPercentTJ = spin( 10, 500, 100 );
    grid->Add( m_spLenPercentTJ, wxGBPosition( 0, 1 ), wxGBSpan( 1, 1 ), wxALIGN_CENTER_VERTICAL | wxEXPAND, 5 );
    grid->Add( percentOfW(), wxGBPosition( 0, 2 ), wxGBSpan( 1, 1 ), wxEXPAND | wxALIGN_CENTER_VERTICAL, 5 );

    wxStaticText* maxLenLabel = new wxStaticText( this, wxID_ANY, _( "Maximum length (L):" ) );
    wxTextCtrl*   maxLenCtrl = new wxTextCtrl( this, wxID_ANY );
    wxStaticText* maxLenUnits = new wxStaticText( this, wxID_ANY, _( "mm" ) );
    grid->Add( maxLenLabel, wxGBPosition( 1, 0 ), wxGBSpan( 1, 1 ), wxALIGN_CENTER_VERTICAL, 5 );
    grid->Add( maxLenCtrl, wxGBPosition( 1, 1 ), wxGBSpan( 1, 1 ), wxALIGN_CENTER_VERTICAL | wxEXPAND, 5 );
    grid->Add( maxLenUnits, wxGBPosition( 1, 2 ), wxGBSpan( 1, 1 ), wxALIGN_CENTER_VERTICAL, 5 );

    // Best width (W): the whole span along the crossing track, centred on the stem
    wxStaticText* widthLabel = new wxStaticText( this, wxID_ANY, _( "Best width (W):" ) );
    widthLabel->SetToolTip( _( "The whole span of the two fillets along the crossing track, "
                               "centred on the stem, as a share of the crossing track width (w)." ) );
    grid->Add( widthLabel, wxGBPosition( 3, 0 ), wxGBSpan( 1, 1 ), wxALIGN_CENTER_VERTICAL, 5 );
    m_spWidthPercentTJ = spin( 100, 1000, 300 );
    grid->Add( m_spWidthPercentTJ, wxGBPosition( 3, 1 ), wxGBSpan( 1, 1 ), wxALIGN_CENTER_VERTICAL | wxEXPAND, 5 );
    grid->Add( percentOfW(), wxGBPosition( 3, 2 ), wxGBSpan( 1, 1 ), wxEXPAND | wxALIGN_CENTER_VERTICAL, 5 );

    wxStaticText* maxWidthLabel = new wxStaticText( this, wxID_ANY, _( "Maximum width (W):" ) );
    wxTextCtrl*   maxWidthCtrl = new wxTextCtrl( this, wxID_ANY );
    wxStaticText* maxWidthUnits = new wxStaticText( this, wxID_ANY, _( "mm" ) );
    grid->Add( maxWidthLabel, wxGBPosition( 4, 0 ), wxGBSpan( 1, 1 ), wxALIGN_CENTER_VERTICAL, 5 );
    grid->Add( maxWidthCtrl, wxGBPosition( 4, 1 ), wxGBSpan( 1, 1 ), wxALIGN_CENTER_VERTICAL | wxEXPAND, 5 );
    grid->Add( maxWidthUnits, wxGBPosition( 4, 2 ), wxGBSpan( 1, 1 ), wxALIGN_CENTER_VERTICAL, 5 );

    // The widest stem that gets fillets, as a share of the crossing track width
    wxStaticText* stemLabel = new wxStaticText( this, wxID_ANY, _( "Stem width limit:" ) );
    stemLabel->SetToolTip( _( "Widest stem, as a share of the crossing track width (w), that "
                              "gets fillets.\n100 fillets every stem up to as wide as the "
                              "crossing track." ) );
    grid->Add( stemLabel, wxGBPosition( 3, 3 ), wxGBSpan( 1, 1 ), wxALIGN_CENTER_VERTICAL | wxLEFT, 40 );
    m_spStemPercentTJ = spin( 10, 200, 100 );
    grid->Add( m_spStemPercentTJ, wxGBPosition( 3, 4 ), wxGBSpan( 1, 1 ), wxALIGN_CENTER_VERTICAL, 5 );
    grid->Add( percentOfW(), wxGBPosition( 3, 5 ), wxGBSpan( 1, 1 ), wxEXPAND | wxALIGN_CENTER_VERTICAL, 5 );

    wxStaticText* note = new wxStaticText( this, wxID_ANY,
            _( "Fillets shrink, or are left out, to keep clear of other nets, keepouts and the "
               "board edge." ) );
    note->SetFont( KIUI::GetInfoFont( this ).Italic() );
    grid->Add( note, wxGBPosition( 0, 3 ), wxGBSpan( 2, 3 ), wxALIGN_CENTER_VERTICAL | wxLEFT, 40 );

    m_cbCurvedEdgesTJ = new wxCheckBox( this, wxID_ANY, _( "Curved edges" ) );
    m_cbCurvedEdgesTJ->SetValue( true );
    grid->Add( m_cbCurvedEdgesTJ, wxGBPosition( 6, 0 ), wxGBSpan( 1, 1 ), 0, 5 );

    columns->Add( grid, 0, wxEXPAND | wxLEFT, 20 );
    m_gridSizer->Add( columns, 1, wxEXPAND | wxTOP, 5 );
    m_gridSizer->Add( 0, 5, 0, wxEXPAND, 5 );

    m_teardropMaxLenTJ = std::make_unique<UNIT_BINDER>( aFrame, maxLenLabel, maxLenCtrl, maxLenUnits );
    m_teardropMaxWidthTJ = std::make_unique<UNIT_BINDER>( aFrame, maxWidthLabel, maxWidthCtrl, maxWidthUnits );

    Layout();
    GetSizer()->Fit( this );
}


bool PANEL_SETUP_TEARDROPS::TransferDataToWindow()
{
    TEARDROP_PARAMETERS_LIST* prmsList = m_BrdSettings->GetTeadropParamsList();

    TEARDROP_PARAMETERS* prms = prmsList->GetParameters( TARGET_ROUND );
    m_teardropMaxLenRound.SetValue( prms->m_TdMaxLen );
    m_teardropMaxWidthRound.SetValue( prms->m_TdMaxWidth );
    m_spLenPercent->SetValue( prms->m_BestLengthRatio *100.0 );
    m_spWidthPercent->SetValue( prms->m_BestWidthRatio *100.0 );
    m_spTeardropHDPercent->SetValue( prms->m_WidthtoSizeFilterRatio*100.0 );
    m_cbPreferZoneConnection->SetValue( !prms->m_TdOnPadsInZones );
    m_cbTeardropsUseNextTrack->SetValue( prms->m_AllowUseTwoTracks );
    m_cbCurvedEdges->SetValue( prms->m_CurvedEdges );

    prms = prmsList->GetParameters( TARGET_RECT );
    m_teardropMaxLenRect.SetValue( prms->m_TdMaxLen );
    m_teardropMaxWidthRect.SetValue( prms->m_TdMaxWidth );
    m_spLenPercent1->SetValue( prms->m_BestLengthRatio *100.0 );
    m_spWidthPercent1->SetValue( prms->m_BestWidthRatio *100.0 );
    m_spTeardropHDPercent1->SetValue( prms->m_WidthtoSizeFilterRatio*100.0 );
    m_cbPreferZoneConnection1->SetValue( !prms->m_TdOnPadsInZones );
    m_cbTeardropsUseNextTrack1->SetValue( prms->m_AllowUseTwoTracks );
    m_cbCurvedEdges1->SetValue( prms->m_CurvedEdges );

    prms = prmsList->GetParameters( TARGET_TRACK );
    m_teardropMaxLenT2T.SetValue( prms->m_TdMaxLen );
    m_teardropMaxWidthT2T.SetValue( prms->m_TdMaxWidth );
    m_spLenPercent2->SetValue( prms->m_BestLengthRatio *100.0 );
    m_spWidthPercent2->SetValue( prms->m_BestWidthRatio *100.0 );
    m_spTeardropHDPercent2->SetValue( prms->m_WidthtoSizeFilterRatio*100.0 );
    m_cbTeardropsUseNextTrack2->SetValue( prms->m_AllowUseTwoTracks );
    m_cbCurvedEdges2->SetValue( prms->m_CurvedEdges );

    prms = prmsList->GetParameters( TARGET_TJUNCTION );
    m_teardropMaxLenTJ->SetValue( prms->m_TdMaxLen );
    m_teardropMaxWidthTJ->SetValue( prms->m_TdMaxWidth );
    m_spLenPercentTJ->SetValue( prms->m_BestLengthRatio * 100.0 );
    m_spWidthPercentTJ->SetValue( prms->m_BestWidthRatio * 100.0 );
    m_spStemPercentTJ->SetValue( prms->m_WidthtoSizeFilterRatio * 100.0 );
    m_cbCurvedEdgesTJ->SetValue( prms->m_CurvedEdges );

    return true;
}


bool PANEL_SETUP_TEARDROPS::TransferDataFromWindow()
{
    TEARDROP_PARAMETERS_LIST* prmsList = m_BrdSettings->GetTeadropParamsList();

    TEARDROP_PARAMETERS* prms = prmsList->GetParameters( TARGET_ROUND );
    prms->m_BestLengthRatio = m_spLenPercent->GetValue() / 100.0;
    prms->m_BestWidthRatio = m_spWidthPercent->GetValue() / 100.0;
    prms->m_TdMaxLen = m_teardropMaxLenRound.GetIntValue();
    prms->m_TdMaxWidth = m_teardropMaxWidthRound.GetIntValue();
    prms->m_CurvedEdges = m_cbCurvedEdges->GetValue();
    prms->m_WidthtoSizeFilterRatio = m_spTeardropHDPercent->GetValue() / 100.0;
    prms->m_TdOnPadsInZones = !m_cbPreferZoneConnection->GetValue();
    prms->m_AllowUseTwoTracks = m_cbTeardropsUseNextTrack->GetValue();

    prms = prmsList->GetParameters( TARGET_RECT );
    prms->m_BestLengthRatio = m_spLenPercent1->GetValue() / 100.0;
    prms->m_BestWidthRatio = m_spWidthPercent1->GetValue() / 100.0;
    prms->m_TdMaxLen = m_teardropMaxLenRect.GetIntValue();
    prms->m_TdMaxWidth = m_teardropMaxWidthRect.GetIntValue();
    prms->m_CurvedEdges = m_cbCurvedEdges1->GetValue();
    prms->m_WidthtoSizeFilterRatio = m_spTeardropHDPercent1->GetValue() / 100.0;
    prms->m_TdOnPadsInZones = !m_cbPreferZoneConnection1->GetValue();
    prms->m_AllowUseTwoTracks = m_cbTeardropsUseNextTrack1->GetValue();

    prms = prmsList->GetParameters( TARGET_TRACK );
    prms->m_BestLengthRatio = m_spLenPercent2->GetValue() / 100.0;
    prms->m_BestWidthRatio = m_spWidthPercent2->GetValue() / 100.0;
    prms->m_TdMaxLen = m_teardropMaxLenT2T.GetIntValue();
    prms->m_TdMaxWidth = m_teardropMaxWidthT2T.GetIntValue();
    prms->m_CurvedEdges = m_cbCurvedEdges2->GetValue();
    prms->m_WidthtoSizeFilterRatio = m_spTeardropHDPercent2->GetValue() / 100.0;
    prms->m_AllowUseTwoTracks = m_cbTeardropsUseNextTrack2->GetValue();

    prms = prmsList->GetParameters( TARGET_TJUNCTION );
    prms->m_BestLengthRatio = m_spLenPercentTJ->GetValue() / 100.0;
    prms->m_BestWidthRatio = m_spWidthPercentTJ->GetValue() / 100.0;
    prms->m_TdMaxLen = m_teardropMaxLenTJ->GetIntValue();
    prms->m_TdMaxWidth = m_teardropMaxWidthTJ->GetIntValue();
    prms->m_CurvedEdges = m_cbCurvedEdgesTJ->GetValue();
    prms->m_WidthtoSizeFilterRatio = m_spStemPercentTJ->GetValue() / 100.0;

    return true;
}


void PANEL_SETUP_TEARDROPS::ImportSettingsFrom( BOARD* aBoard )
{
    BOARD_DESIGN_SETTINGS* savedSettings = m_BrdSettings;

    m_BrdSettings = &aBoard->GetDesignSettings();
    TransferDataToWindow();

    m_BrdSettings = savedSettings;
}
