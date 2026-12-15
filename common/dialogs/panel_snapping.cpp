/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 3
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

#include <algorithm>

#include <config_map.h>
#include <dialogs/panel_snapping.h>

#include <wx/spinctrl.h>
#include <wx/stattext.h>


std::vector<MAGNETIC_OPTIONS> MagneticSnapOptions( bool aRouting )
{
    if( aRouting )
    {
        return { MAGNETIC_OPTIONS::NO_EFFECT, MAGNETIC_OPTIONS::CAPTURE_CURSOR_IN_TRACK_TOOL,
                 MAGNETIC_OPTIONS::CAPTURE_ALWAYS };
    }

    return { MAGNETIC_OPTIONS::NO_EFFECT, MAGNETIC_OPTIONS::CAPTURE_ALWAYS };
}


int MagneticSnapIndex( const std::vector<MAGNETIC_OPTIONS>& aOptions, MAGNETIC_OPTIONS aValue )
{
    auto it = std::find( aOptions.begin(), aOptions.end(), aValue );

    if( it == aOptions.end() )
        it = std::find( aOptions.begin(), aOptions.end(), MAGNETIC_OPTIONS::NO_EFFECT );

    return it == aOptions.end() ? 0 : static_cast<int>( std::distance( aOptions.begin(), it ) );
}


MAGNETIC_OPTIONS MagneticSnapValue( const std::vector<MAGNETIC_OPTIONS>& aOptions, int aIndex )
{
    if( aIndex < 0 || aIndex >= static_cast<int>( aOptions.size() ) )
        return MAGNETIC_OPTIONS::NO_EFFECT;

    return aOptions[aIndex];
}


static wxString magneticOptionLabel( MAGNETIC_OPTIONS aOption )
{
    switch( aOption )
    {
    case MAGNETIC_OPTIONS::NO_EFFECT:                    return _( "Never" );
    case MAGNETIC_OPTIONS::CAPTURE_CURSOR_IN_TRACK_TOOL: return _( "When routing tracks" );
    case MAGNETIC_OPTIONS::CAPTURE_ALWAYS:               return _( "Always" );
    }

    return wxEmptyString;
}


static void fillMagneticChoice( wxChoice* aChoice, const std::vector<MAGNETIC_OPTIONS>& aOptions )
{
    for( MAGNETIC_OPTIONS option : aOptions )
        aChoice->Append( magneticOptionLabel( option ) );
}


// The m_gridSnapChoice entries, in the form's order.
static const UTIL::CFG_MAP<KIGFX::GRID_SNAPPING> gridSnapModeMap = {
    // clang-format off
    { KIGFX::GRID_SNAPPING::ALWAYS,    0 },  // Default
    { KIGFX::GRID_SNAPPING::WITH_GRID, 1 },
    { KIGFX::GRID_SNAPPING::NEVER,     2 },
    // clang-format on
};


PANEL_SNAPPING::PANEL_SNAPPING( wxWindow* aParent, FRAME_T aFrameType, KIGFX::GRID_SNAPPING* aGridSnap,
                                SNAP_INFERENCE_SETTINGS* aInference, MAGNETIC_SETTINGS* aMagnetics,
                                std::function<VALUES()> aDefaults ) :
        PANEL_SNAPPING_BASE( aParent ),
        m_routing( aFrameType == FRAME_PCB_EDITOR ),
        m_gridSnap( aGridSnap ),
        m_inference( aInference ),
        m_magnetics( aMagnetics ),
        m_defaults( std::move( aDefaults ) )
{
    wxASSERT( gridSnapModeMap.size() == static_cast<size_t>( m_gridSnapChoice->GetCount() ) );

    m_padOptions = MagneticSnapOptions( m_routing );
    m_trackOptions = MagneticSnapOptions( true );
    m_graphicsOptions = MagneticSnapOptions( false );

    fillMagneticChoice( m_padSnapChoice, m_padOptions );
    fillMagneticChoice( m_trackSnapChoice, m_trackOptions );
    fillMagneticChoice( m_graphicsSnapChoice, m_graphicsOptions );

    m_objectSnappingLabel->Show( m_magnetics != nullptr );
    m_objectSnappingLine->Show( m_magnetics != nullptr );
    m_sizerObjectSnapping->ShowItems( m_magnetics != nullptr );

    // Only the editors that route tracks have tracks to snap to.
    m_trackSnapLabel->Show( m_routing );
    m_trackSnapChoice->Show( m_routing );

    if( m_inference && m_magnetics )
    {
        m_snapSmartGuides = new wxCheckBox( this, wxID_ANY, _( "Smart alignment guides while moving" ) );
        m_snapSmartGuides->SetToolTip( _( "While moving items, brush the cursor over a pad, via, footprint or "
                                          "shape to pick it up as a reference. Guides then appear through the "
                                          "last three references, and through the midpoint of each pair. Hold "
                                          "Shift to move freely." ) );
        m_sizerSnapInference->Add( m_snapSmartGuides, 0, wxTOP | wxRIGHT | wxLEFT, 5 );

        m_snapSmartGuideDiagonals = new wxCheckBox( this, wxID_ANY, _( "Diagonal and two-point smart guides" ) );
        m_snapSmartGuideDiagonals->SetToolTip( _( "Also offer 45 degree guides through each reference, and guides "
                                                  "along and at right angles to the line joining two references. "
                                                  "A horizontal or vertical guide in reach is always taken first. "
                                                  "Holding Alt while moving offers these guides whether or not "
                                                  "this is checked, and takes them first." ) );
        m_sizerSnapInference->Add( m_snapSmartGuideDiagonals, 0, wxTOP | wxRIGHT | wxLEFT, 5 );

        wxBoxSizer*   toleranceSizer = new wxBoxSizer( wxHORIZONTAL );
        wxStaticText* toleranceLabel = new wxStaticText( this, wxID_ANY, _( "Smart guide snap distance:" ) );
        wxStaticText* toleranceUnits = new wxStaticText( this, wxID_ANY, _( "pixels" ) );

        m_smartGuideTolerance = new wxSpinCtrl( this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
                                                wxSP_ARROW_KEYS, SNAP_SMART_GUIDE_TOLERANCE_MIN,
                                                SNAP_SMART_GUIDE_TOLERANCE_MAX,
                                                SNAP_INFERENCE_SETTINGS().smartGuideTolerance );
        m_smartGuideTolerance->SetToolTip( _( "How close the moving item has to come to a smart guide before it "
                                              "snaps to it" ) );

        toleranceSizer->Add( toleranceLabel, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 24 );
        toleranceSizer->Add( m_smartGuideTolerance, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5 );
        toleranceSizer->Add( toleranceUnits, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 5 );
        m_sizerSnapInference->Add( toleranceSizer, 0, wxTOP | wxRIGHT | wxLEFT, 5 );

        m_snapSmartGuides->Bind( wxEVT_CHECKBOX,
                                 [this]( wxCommandEvent& aEvent )
                                 {
                                     m_smartGuideTolerance->Enable( m_snapSmartGuides->GetValue() );
                                     m_snapSmartGuideDiagonals->Enable( m_snapSmartGuides->GetValue() );
                                     aEvent.Skip();
                                 } );
    }

    m_snapInferenceLabel->Show( m_inference != nullptr );
    m_snapInferenceLine->Show( m_inference != nullptr );
    m_sizerSnapInference->ShowItems( m_inference != nullptr );

    Layout();
}


void PANEL_SNAPPING::load( const VALUES& aValues )
{
    m_gridSnapChoice->SetSelection( UTIL::GetConfigForVal( gridSnapModeMap, aValues.gridSnap ) );

    if( m_magnetics )
    {
        m_padSnapChoice->SetSelection( MagneticSnapIndex( m_padOptions, aValues.magnetics.pads ) );

        if( m_routing )
            m_trackSnapChoice->SetSelection( MagneticSnapIndex( m_trackOptions, aValues.magnetics.tracks ) );

        MAGNETIC_OPTIONS graphics = aValues.magnetics.graphics ? MAGNETIC_OPTIONS::CAPTURE_ALWAYS
                                                               : MAGNETIC_OPTIONS::NO_EFFECT;
        m_graphicsSnapChoice->SetSelection( MagneticSnapIndex( m_graphicsOptions, graphics ) );

        m_snapAllLayers->SetValue( aValues.magnetics.allLayers );
    }

    if( m_inference )
    {
        m_snapObjectGeometry->SetValue( aValues.inference.objectGeometry );
        m_snapConstructionExtensions->SetValue( aValues.inference.constructionExtensions );
        m_snapTangentNormal->SetValue( aValues.inference.tangentNormal );
        m_snapAlignmentDistribution->SetValue( aValues.inference.alignmentDistribution );

        if( m_snapSmartGuides )
        {
            m_snapSmartGuides->SetValue( aValues.inference.smartGuides );
            m_smartGuideTolerance->SetValue( aValues.inference.smartGuideTolerance );
            m_smartGuideTolerance->Enable( aValues.inference.smartGuides );
            m_snapSmartGuideDiagonals->SetValue( aValues.inference.smartGuideDiagonals );
            m_snapSmartGuideDiagonals->Enable( aValues.inference.smartGuides );
        }
    }
}


bool PANEL_SNAPPING::TransferDataToWindow()
{
    VALUES values;
    values.gridSnap = *m_gridSnap;

    if( m_magnetics )
        values.magnetics = *m_magnetics;

    if( m_inference )
        values.inference = *m_inference;

    load( values );

    return true;
}


bool PANEL_SNAPPING::TransferDataFromWindow()
{
    *m_gridSnap = UTIL::GetValFromConfig( gridSnapModeMap, m_gridSnapChoice->GetSelection() );

    if( m_magnetics )
    {
        m_magnetics->pads = MagneticSnapValue( m_padOptions, m_padSnapChoice->GetSelection() );

        if( m_routing )
            m_magnetics->tracks = MagneticSnapValue( m_trackOptions, m_trackSnapChoice->GetSelection() );

        m_magnetics->graphics = MagneticSnapValue( m_graphicsOptions, m_graphicsSnapChoice->GetSelection() )
                                        == MAGNETIC_OPTIONS::CAPTURE_ALWAYS;
        m_magnetics->allLayers = m_snapAllLayers->GetValue();
    }

    if( m_inference )
    {
        m_inference->objectGeometry = m_snapObjectGeometry->GetValue();
        m_inference->constructionExtensions = m_snapConstructionExtensions->GetValue();
        m_inference->tangentNormal = m_snapTangentNormal->GetValue();
        m_inference->alignmentDistribution = m_snapAlignmentDistribution->GetValue();

        if( m_snapSmartGuides )
        {
            m_inference->smartGuides = m_snapSmartGuides->GetValue();
            m_inference->smartGuideTolerance = m_smartGuideTolerance->GetValue();
            m_inference->smartGuideDiagonals = m_snapSmartGuideDiagonals->GetValue();
        }
    }

    return true;
}


void PANEL_SNAPPING::ResetPanel()
{
    load( m_defaults() );
}
