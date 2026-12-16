/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "panel_setup_rigid_flex.h"
#include "dialog_structure_properties.h"
#include "dialog_structure_stack_preset.h"

#include <bitmaps.h>
#include <board.h>
#include <board_structure.h>
#include <confirm.h>
#include <dialog_shim.h>
#include <layer_ids.h>
#include <math/util.h>
#include <pcb_edit_frame.h>
#include <widgets/paged_dialog.h>
#include <widgets/std_bitmap_button.h>
#include <widgets/wx_grid.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

#include <wx/button.h>
#include <wx/choicdlg.h>
#include <wx/dcbuffer.h>
#include <wx/notebook.h>
#include <wx/panel.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/tokenzr.h>

namespace
{
/// Colour used for a ply in the cross-section views (category + material).
wxColour plyColour( const BOARD_STRUCTURE_MATERIAL& aMaterial )
{
    const wxString category = wxString::FromUTF8( aMaterial.category ).Lower();
    const wxString material = wxString::FromUTF8( aMaterial.material ).Lower();

    if( category == wxS( "copper" ) )
        return wxColour( 200, 117, 51 );
    if( category.Contains( wxS( "coverlay" ) ) )
        return wxColour( 214, 160, 20 );
    if( category.Contains( wxS( "stiffener" ) ) )
        return wxColour( 150, 155, 160 );
    if( category.Contains( wxS( "adhesive" ) ) || category == wxS( "psa" ) )
        return wxColour( 240, 228, 160 );
    if( category.Contains( wxS( "emi" ) ) )
        return wxColour( 190, 195, 205 );
    if( material.Contains( wxS( "polyimide" ) ) || material.Contains( wxS( "kapton" ) )
        || material.Contains( wxS( "pyralux" ) ) )
        return wxColour( 230, 170, 40 );

    return wxColour( 120, 150, 95 ); // FR4 / prepreg
}

bool isDarkColour( const wxColour& aColor )
{
    return aColor.GetLuminance() < 0.5;
}

wxString formatMm( double aMm, int aDigits = 3 )
{
    return wxString::FromCDouble( aMm, aDigits );
}

wxString formatNmAsMm( int64_t aNm, int aDigits = 3 )
{
    return wxString::FromCDouble( aNm * 1e-6, aDigits );
}

wxString polygonText( const BOARD_STRUCTURE_POLYGON& aPolygon )
{
    wxString result;

    for( const VECTOR2I& point : aPolygon.outline )
    {
        if( !result.empty() )
            result += wxS( "; " );

        result += wxString::Format( wxS( "%.4f,%.4f" ), point.x / 1e6, point.y / 1e6 );
    }

    return result;
}

/// Compact, human readable outline summary for the record grids.
wxString polygonSummary( const BOARD_STRUCTURE_POLYGON& aPolygon, bool aWithPosition = true )
{
    if( aPolygon.outline.empty() )
        return wxEmptyString;

    BOX2I box( aPolygon.outline.front(), VECTOR2I( 0, 0 ) );

    for( const VECTOR2I& p : aPolygon.outline )
        box.Merge( p );

    wxString text = wxString::Format( _( "%zu vertices, %.2f x %.2f mm" ),
                                      aPolygon.outline.size(),
                                      box.GetWidth() / 1e6, box.GetHeight() / 1e6 );

    if( aWithPosition )
        text += wxString::Format( _( " at (%.2f, %.2f)" ), box.GetX() / 1e6, box.GetY() / 1e6 );

    if( !aPolygon.holes.empty() )
        text += wxString::Format( _( ", %zu holes" ), aPolygon.holes.size() );

    return text;
}

bool strictDouble( const wxString& aText, double& aValue )
{
    wxString s = aText;
    s.Trim( true ).Trim( false );
    return !s.empty() && ( s.ToCDouble( &aValue ) || s.ToDouble( &aValue ) )
           && std::isfinite( aValue );
}

std::string uniqueId( const std::set<std::string>& aUsed, const std::string& aPrefix )
{
    for( size_t idx = 1;; ++idx )
    {
        std::string candidate = aPrefix + std::to_string( idx );

        if( !aUsed.contains( candidate ) )
            return candidate;
    }
}

wxString copperLayerNames( const BOARD* aBoard, const BOARD_STRUCTURE_STACK& aStack )
{
    wxString copper;

    for( int layer : aStack.copper_layers )
    {
        if( !copper.empty() )
            copper += wxS( ", " );

        copper += aBoard ? aBoard->GetLayerName( static_cast<PCB_LAYER_ID>( layer ) )
                         : LayerName( static_cast<PCB_LAYER_ID>( layer ) );
    }

    return copper;
}

/**
 * Native KiCad DIALOG_SHIM editor for one regional sub-stack: ordered plies
 * with category, material, copper layer, thickness tolerances, Dk/Df and
 * physical Z offset, plus a live, theme-compliant cross-section preview.
 */
class STACK_LAYERS_DIALOG : public DIALOG_SHIM
{
    enum COL
    {
        C_ID = 0,
        C_CATEGORY,
        C_MATERIAL,
        C_LAYER,
        C_THK,
        C_MIN,
        C_MAX,
        C_DK,
        C_DF,
        C_Z,
        C_COUNT
    };

public:
    STACK_LAYERS_DIALOG( wxWindow* aParent, const BOARD* aBoard, BOARD_STRUCTURE_STACK& aStack ) :
            DIALOG_SHIM( aParent, wxID_ANY,
                         wxString::Format( _( "Sub-Stack Layers: %s" ),
                                           wxString::FromUTF8( aStack.name ) ),
                         wxDefaultPosition, wxSize( 1280, 620 ),
                         wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER,
                         wxS( "RigidFlexStackLayers" ) ),
            m_board( aBoard ),
            m_stack( aStack ),
            m_working( aStack )
    {
        m_layerNames.Add( wxS( "-" ) );

        for( PCB_LAYER_ID layer : LSET::AllCuMask().Seq() )
        {
            if( !aBoard || aBoard->IsLayerEnabled( layer ) )
            {
                m_layerNames.Add( aBoard ? aBoard->GetLayerName( layer ) : LayerName( layer ) );
                m_layerIds.push_back( layer );
            }
        }

        auto* root = new wxBoxSizer( wxVERTICAL );
        auto* hint = new wxStaticText(
                this, wxID_ANY,
                _( "Plies are listed top to bottom. Copper plies reference the board copper layer "
                   "they carry; shared layers must keep the same Z offset in every sub-stack." ) );
        root->Add( hint, 0, wxEXPAND | wxALL, 8 );

        m_grid = new WX_GRID( this, wxID_ANY );
        m_grid->CreateGrid( 0, C_COUNT );
        m_grid->EnableDragRowSize( false );
        m_grid->SetRowLabelSize( 34 );
        m_grid->SetSelectionMode( wxGrid::wxGridSelectRows );

        const wxString labels[C_COUNT] = {
            _( "ID" ),        _( "Category" ), _( "Material" ), _( "Copper Layer" ),
            _( "Thickness (mm)" ), _( "Min (mm)" ), _( "Max (mm)" ), _( "Dk" ),
            _( "Df" ),        _( "Z Bottom (mm)" )
        };
        const int widths[C_COUNT] = { 90, 100, 220, 115, 115, 85, 85, 60, 70, 115 };

        for( int col = 0; col < C_COUNT; ++col )
        {
            m_grid->SetColLabelValue( col, labels[col] );
            m_grid->SetColSize( col, widths[col] );
        }

        wxArrayString categories;
        for( const char* c : { "copper", "dielectric", "prepreg", "adhesive", "coverlay",
                               "stiffener", "psa", "emi_shield" } )
        {
            categories.Add( wxString::FromUTF8( c ) );
        }

        wxGridCellAttr* categoryAttr = new wxGridCellAttr;
        categoryAttr->SetEditor( new wxGridCellChoiceEditor( categories, true ) );
        m_grid->SetColAttr( C_CATEGORY, categoryAttr );

        wxGridCellAttr* layerAttr = new wxGridCellAttr;
        layerAttr->SetEditor( new wxGridCellChoiceEditor( m_layerNames ) );
        m_grid->SetColAttr( C_LAYER, layerAttr );

        for( int col : { C_THK, C_MIN, C_MAX, C_DK, C_DF, C_Z } )
        {
            wxGridCellAttr* attr = new wxGridCellAttr;
            attr->SetAlignment( wxALIGN_RIGHT, wxALIGN_CENTER );
            m_grid->SetColAttr( col, attr );
        }

        m_grid->Bind( wxEVT_GRID_CELL_CHANGED,
                      [this]( wxGridEvent& aEvent )
                      {
                          refreshSummary();
                          aEvent.Skip();
                      } );

        auto* body = new wxBoxSizer( wxHORIZONTAL );
        body->Add( m_grid, 1, wxEXPAND | wxRIGHT, 8 );

        m_section = new wxPanel( this, wxID_ANY, wxDefaultPosition, wxSize( 260, -1 ) );
        m_section->SetBackgroundStyle( wxBG_STYLE_PAINT );
        m_section->Bind( wxEVT_PAINT, &STACK_LAYERS_DIALOG::onPaintSection, this );
        body->Add( m_section, 0, wxEXPAND );

        root->Add( body, 1, wxEXPAND | wxLEFT | wxRIGHT, 8 );

        m_summary = new wxStaticText( this, wxID_ANY, wxEmptyString );
        root->Add( m_summary, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 8 );

        auto* btnRow = new wxBoxSizer( wxHORIZONTAL );

        auto addIconBtn = [&]( BITMAPS aBmp, const wxString& aTip, int aId )
        {
            auto* b = new STD_BITMAP_BUTTON( this, aId, wxNullBitmap );
            b->SetBitmap( KiBitmapBundle( aBmp ) );
            b->SetToolTip( aTip );
            btnRow->Add( b, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4 );
            b->Bind( wxEVT_BUTTON, &STACK_LAYERS_DIALOG::onActionButton, this );
            return b;
        };

        addIconBtn( BITMAPS::small_plus, _( "Add ply" ), wxID_ADD );
        addIconBtn( BITMAPS::small_trash, _( "Delete selected ply" ), wxID_REMOVE );
        addIconBtn( BITMAPS::small_up, _( "Move ply up" ), wxID_UP );
        addIconBtn( BITMAPS::small_down, _( "Move ply down" ), wxID_DOWN );

        auto* restackBtn = new wxButton( this, wxID_REFRESH, _( "Restack Z" ) );
        restackBtn->SetToolTip(
                _( "Recompute Z bottom offsets from ply order, centred on the flex polyimide core" ) );
        restackBtn->Bind( wxEVT_BUTTON, &STACK_LAYERS_DIALOG::onActionButton, this );
        btnRow->Add( restackBtn, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 6 );

        btnRow->AddStretchSpacer();

        auto* stdBtns = new wxStdDialogButtonSizer;
        stdBtns->AddButton( new wxButton( this, wxID_OK ) );
        stdBtns->AddButton( new wxButton( this, wxID_CANCEL ) );
        stdBtns->Realize();
        btnRow->Add( stdBtns, 0, wxALIGN_CENTER_VERTICAL );

        root->Add( btnRow, 0, wxEXPAND | wxALL, 8 );
        SetSizer( root );

        // Display top ply first (largest Z).
        std::vector<size_t> order( m_working.layers.size() );
        for( size_t i = 0; i < order.size(); ++i )
            order[i] = i;

        std::stable_sort( order.begin(), order.end(),
                          [&]( size_t a, size_t b )
                          {
                              return m_working.layers[a].z_offset_nm
                                     > m_working.layers[b].z_offset_nm;
                          } );

        for( size_t i : order )
            addLayerRow( m_working.layers[i] );

        m_grid->AutoSizeColumns( false );
        for( int col = 0; col < C_COUNT; ++col )
            m_grid->SetColSize( col, std::max( m_grid->GetColSize( col ) + 14, widths[col] ) );

        refreshSummary();
        finishDialogSettings();
        CentreOnParent();
    }

    bool TransferDataFromWindow() override
    {
        if( !validateAndCommit() )
        {
            DisplayErrorMessage( this, m_error );
            return false;
        }

        return true;
    }

private:
    wxString layerName( int aLayer ) const
    {
        for( size_t i = 0; i < m_layerIds.size(); ++i )
            if( m_layerIds[i] == aLayer )
                return m_layerNames[i + 1];

        return wxS( "-" );
    }

    int layerId( const wxString& aName ) const
    {
        for( size_t i = 0; i < m_layerIds.size(); ++i )
            if( m_layerNames[i + 1] == aName )
                return m_layerIds[i];

        return -1;
    }

    static wxString num( double aValue, int aDigits = 4 )
    {
        return wxString::FromCDouble( aValue, aDigits );
    }

    void addLayerRow( const BOARD_STRUCTURE_STACK::LAYER_INSTANCE& aLayer )
    {
        m_grid->AppendRows();
        const int row = m_grid->GetNumberRows() - 1;
        const BOARD_STRUCTURE_MATERIAL* material = nullptr;

        for( const auto& candidate : m_working.materials )
        {
            if( candidate.id == aLayer.material_id )
            {
                material = &candidate;
                break;
            }
        }

        m_grid->SetCellValue( row, C_ID, wxString::FromUTF8( aLayer.material_id ) );
        m_grid->SetCellValue( row, C_LAYER, layerName( aLayer.global_copper_layer ) );
        m_grid->SetCellValue( row, C_Z, num( aLayer.z_offset_nm / 1e6 ) );

        if( !material )
            return;

        m_grid->SetCellValue( row, C_CATEGORY, wxString::FromUTF8( material->category ) );
        m_grid->SetCellValue( row, C_MATERIAL, wxString::FromUTF8( material->material ) );
        m_grid->SetCellValue( row, C_THK, num( material->thickness_nm / 1e6 ) );
        m_grid->SetCellValue( row, C_MIN, num( material->min_thickness_nm / 1e6 ) );
        m_grid->SetCellValue( row, C_MAX, num( material->max_thickness_nm / 1e6 ) );
        m_grid->SetCellValue( row, C_DK,
                              material->dielectric_constant > 0
                                      ? num( material->dielectric_constant, 2 )
                                      : wxString() );
        m_grid->SetCellValue( row, C_DF,
                              material->loss_tangent > 0 ? num( material->loss_tangent, 4 )
                                                         : wxString() );
    }

    void swapRows( int a, int b )
    {
        for( int col = 0; col < C_COUNT; ++col )
        {
            wxString value = m_grid->GetCellValue( a, col );
            m_grid->SetCellValue( a, col, m_grid->GetCellValue( b, col ) );
            m_grid->SetCellValue( b, col, value );
        }
    }

    void onActionButton( wxCommandEvent& aEvent )
    {
        m_grid->CommitPendingChanges();
        const int row = m_grid->GetGridCursorRow();

        if( aEvent.GetId() == wxID_ADD )
        {
            m_grid->AppendRows();
            const int r = m_grid->GetNumberRows() - 1;
            m_grid->SetCellValue( r, C_ID,
                                  wxString::Format( wxS( "%s-%d" ),
                                                    wxString::FromUTF8( m_working.id ), r + 1 ) );
            m_grid->SetCellValue( r, C_CATEGORY, wxS( "dielectric" ) );
            m_grid->SetCellValue( r, C_MATERIAL, wxS( "Polyimide" ) );
            m_grid->SetCellValue( r, C_LAYER, wxS( "-" ) );

            for( int col : { C_THK, C_MIN, C_MAX } )
                m_grid->SetCellValue( r, col, num( 0.025 ) );

            m_grid->SetCellValue( r, C_Z, num( 0.0 ) );
            m_grid->SetGridCursor( r, C_MATERIAL );
        }
        else if( aEvent.GetId() == wxID_REFRESH )
        {
            restack();
        }
        else if( row >= 0 && row < m_grid->GetNumberRows() )
        {
            if( aEvent.GetId() == wxID_REMOVE )
            {
                m_grid->DeleteRows( row );
            }
            else
            {
                const int other = aEvent.GetId() == wxID_UP ? row - 1 : row + 1;

                if( other >= 0 && other < m_grid->GetNumberRows() )
                {
                    swapRows( row, other );
                    m_grid->SetGridCursor( other, 0 );
                }
            }
        }

        refreshSummary();
    }

    /// Recompute Z offsets from row order, keeping the first polyimide core
    /// centred on Z = 0 (the common flex datum).
    void restack()
    {
        const int           rows = m_grid->GetNumberRows();
        std::vector<double> thicknesses( rows, 0.0 );
        double              total = 0.0;
        int                 core  = -1;

        for( int r = 0; r < rows; ++r )
        {
            strictDouble( m_grid->GetCellValue( r, C_THK ), thicknesses[r] );
            const wxString cat = m_grid->GetCellValue( r, C_CATEGORY ).Lower();

            if( core < 0 && cat == wxS( "dielectric" )
                && m_grid->GetCellValue( r, C_MATERIAL ).Lower().Contains( wxS( "polyimide" ) ) )
            {
                core = r;
            }

            total += thicknesses[r];
        }

        double z = 0.0;

        if( core >= 0 )
        {
            for( int r = 0; r < core; ++r )
                z += thicknesses[r];

            z += thicknesses[core] / 2.0;
        }
        else
        {
            z = total / 2.0;
        }

        for( int r = 0; r < rows; ++r )
        {
            z -= thicknesses[r];
            m_grid->SetCellValue( r, C_Z, num( z ) );
        }
    }

    void refreshSummary()
    {
        double total  = 0.0;
        int    copper = 0;

        for( int r = 0; r < m_grid->GetNumberRows(); ++r )
        {
            double t = 0.0;
            strictDouble( m_grid->GetCellValue( r, C_THK ), t );
            total += std::max( 0.0, t );

            if( m_grid->GetCellValue( r, C_CATEGORY ).Lower() == wxS( "copper" ) )
                ++copper;
        }

        m_summary->SetLabel(
                wxString::Format( _( "%s sub-stack: %d plies, %d copper layers, finished thickness %s mm" ),
                                  m_working.kind == BOARD_STRUCTURE_STACK_KIND::FLEX ? _( "Flex" )
                                                                                     : _( "Rigid" ),
                                  m_grid->GetNumberRows(), copper, num( total, 3 ) ) );
        m_section->Refresh();
    }

    void onPaintSection( wxPaintEvent& )
    {
        wxAutoBufferedPaintDC dc( m_section );
        const wxSize          size = m_section->GetClientSize();
        const wxColour        bg = wxSystemSettings::GetColour( wxSYS_COLOUR_WINDOW );
        const wxColour        fg = wxSystemSettings::GetColour( wxSYS_COLOUR_WINDOWTEXT );
        const wxColour        border = wxSystemSettings::GetColour( wxSYS_COLOUR_BTNSHADOW );

        dc.SetBackground( wxBrush( bg ) );
        dc.Clear();

        dc.SetPen( wxPen( border, 1 ) );
        dc.SetBrush( *wxTRANSPARENT_BRUSH );
        dc.DrawRectangle( 0, 0, size.x, size.y );

        const int rows = m_grid->GetNumberRows();

        if( rows == 0 )
            return;

        std::vector<double> t( rows, 0.0 );
        double              total = 0.0;

        for( int r = 0; r < rows; ++r )
        {
            strictDouble( m_grid->GetCellValue( r, C_THK ), t[r] );
            total += std::max( 0.0, t[r] );
        }

        const int    minBand   = 15;
        const int    available = std::max( rows * minBand, size.y - 20 );
        const double scale     = total > 0 ? ( available - rows * minBand ) / total : 0.0;
        int          y         = 10;

        dc.SetFont( wxFont( wxFontInfo( 8 ) ) );

        for( int r = 0; r < rows; ++r )
        {
            BOARD_STRUCTURE_MATERIAL m;
            m.category = m_grid->GetCellValue( r, C_CATEGORY ).ToUTF8().data();
            m.material = m_grid->GetCellValue( r, C_MATERIAL ).ToUTF8().data();

            const int h = minBand + KiROUND( std::max( 0.0, t[r] ) * scale );
            dc.SetPen( wxPen( border ) );
            dc.SetBrush( wxBrush( plyColour( m ) ) );
            dc.DrawRectangle( 8, y, 84, h );

            wxString label = m_grid->GetCellValue( r, C_LAYER );
            if( label == wxS( "-" ) || label.empty() )
                label = m_grid->GetCellValue( r, C_CATEGORY );

            const wxString fullText = wxString::Format( wxS( "%s  %s mm" ), label,
                                                        m_grid->GetCellValue( r, C_THK ) );
            dc.SetClippingRegion( 98, y, std::max( 1, size.x - 104 ), h );
            dc.SetTextForeground( fg );
            dc.DrawText( fullText, 100, y + h / 2 - dc.GetCharHeight() / 2 );
            dc.DestroyClippingRegion();
            y += h;
        }
    }

    bool validateAndCommit()
    {
        m_error.clear();
        m_grid->CommitPendingChanges();

        std::vector<BOARD_STRUCTURE_STACK::LAYER_INSTANCE> layers;
        std::vector<BOARD_STRUCTURE_MATERIAL>              materials;
        std::set<int>                                      copperLayerSet;
        std::vector<std::pair<int64_t, int>>               copperByHeight;
        std::set<std::string>                              materialIds;

        for( int row = 0; row < m_grid->GetNumberRows(); ++row )
        {
            auto invalid = [&]( const wxString& aMessage, int aCol )
            {
                m_error = wxString::Format( _( "Row %d: %s" ), row + 1, aMessage );
                m_grid->SetGridCursor( row, aCol );
                m_grid->MakeCellVisible( row, aCol );
                return false;
            };

            const wxString id       = m_grid->GetCellValue( row, C_ID ).Trim( true ).Trim( false );
            const wxString category = m_grid->GetCellValue( row, C_CATEGORY ).Trim( true ).Trim( false ).Lower();

            if( id.empty() || category.empty() )
                return invalid( _( "ID and category are required." ), C_ID );

            double thickness = 0, minThickness = 0, maxThickness = 0, z = 0, dk = 0, df = 0;
            const wxString dkText = m_grid->GetCellValue( row, C_DK ).Trim( true ).Trim( false );
            const wxString dfText = m_grid->GetCellValue( row, C_DF ).Trim( true ).Trim( false );

            if( !strictDouble( m_grid->GetCellValue( row, C_THK ), thickness )
                || !strictDouble( m_grid->GetCellValue( row, C_MIN ), minThickness )
                || !strictDouble( m_grid->GetCellValue( row, C_MAX ), maxThickness )
                || !strictDouble( m_grid->GetCellValue( row, C_Z ), z )
                || ( !dkText.empty() && !strictDouble( dkText, dk ) )
                || ( !dfText.empty() && !strictDouble( dfText, df ) )
                || thickness <= 0 || minThickness < 0 || maxThickness < minThickness
                || ( maxThickness > 0 && ( minThickness > thickness || thickness > maxThickness ) ) )
            {
                return invalid( _( "Thickness, tolerances, Dk/Df, and Z must be numeric; min <= nominal <= max." ),
                                C_THK );
            }

            if( ( dk != 0 && dk < 1.0 ) || df < 0 || df >= 1.0 )
                return invalid( _( "Dk must be at least 1 and Df between 0 and 1." ), C_DK );

            const int copper = layerId( m_grid->GetCellValue( row, C_LAYER ) );

            if( ( category == wxS( "copper" ) ) != ( copper >= 0 ) )
                return invalid( _( "Copper plies, and only copper plies, require a board copper layer." ),
                                C_LAYER );

            if( copper >= 0 && !copperLayerSet.insert( copper ).second )
                return invalid( _( "Copper layer is already assigned to another ply." ), C_LAYER );

            BOARD_STRUCTURE_MATERIAL material;
            material.id = id.ToUTF8().data();

            if( !materialIds.insert( material.id ).second )
                return invalid( _( "Ply ID is duplicated." ), C_ID );

            material.category = category.ToUTF8().data();
            material.material = m_grid->GetCellValue( row, C_MATERIAL ).Trim( true ).Trim( false ).ToUTF8().data();

            if( material.material.empty() )
                material.material = material.category;

            material.thickness_nm        = static_cast<int64_t>( std::llround( thickness * 1e6 ) );
            material.min_thickness_nm    = static_cast<int64_t>( std::llround( minThickness * 1e6 ) );
            material.max_thickness_nm    = static_cast<int64_t>( std::llround( maxThickness * 1e6 ) );
            material.dielectric_constant = dk;
            material.loss_tangent        = df;

            const int64_t zNm = static_cast<int64_t>( std::llround( z * 1e6 ) );
            materials.push_back( material );
            layers.push_back( { material.id, copper, zNm } );

            if( copper >= 0 )
                copperByHeight.emplace_back( zNm, copper );
        }

        m_working.materials = std::move( materials );
        m_working.layers    = std::move( layers );

        std::stable_sort( copperByHeight.begin(), copperByHeight.end(),
                          []( const auto& a, const auto& b ) { return a.first > b.first; } );

        m_working.copper_layers.clear();
        for( const auto& copper : copperByHeight )
            m_working.copper_layers.push_back( copper.second );

        m_stack = std::move( m_working );
        return true;
    }

    const BOARD*              m_board;
    BOARD_STRUCTURE_STACK&    m_stack;
    BOARD_STRUCTURE_STACK     m_working;
    WX_GRID*                  m_grid;
    wxPanel*                  m_section;
    wxStaticText*             m_summary;
    wxArrayString             m_layerNames;
    std::vector<PCB_LAYER_ID> m_layerIds;
    wxString                  m_error;
};

} // namespace


PANEL_SETUP_RIGID_FLEX::PANEL_SETUP_RIGID_FLEX( wxWindow* aParent, PCB_EDIT_FRAME* aFrame ) :
        RESETTABLE_PANEL( aParent ),
        m_frame( aFrame ),
        m_board( aFrame ? aFrame->GetBoard() : nullptr ),
        m_book( new wxNotebook( this, wxID_ANY ) ),
        m_regions( nullptr ),
        m_stacks( nullptr ),
        m_stiffeners( nullptr ),
        m_coverlays( nullptr ),
        m_bends( nullptr ),
        m_btnAdd( nullptr ),
        m_btnDelete( nullptr ),
        m_btnEdit( nullptr ),
        m_btnStackLayers( nullptr ),
        m_validation( nullptr ),
        m_preview( nullptr ),
        m_syncing( false )
{
    wxBoxSizer* root = new wxBoxSizer( wxVERTICAL );

    root->Add( new wxStaticText(
                       this, wxID_ANY,
                       _( "Define physical rigid/flex regions, regional sub-stacks, stiffeners, "
                          "coverlays, and bend zones. Electrical artwork remains in flat board coordinates." ) ),
               0, wxALL | wxEXPAND, 6 );

    m_preview = new wxPanel( this, wxID_ANY, wxDefaultPosition, wxSize( -1, 260 ) );
    m_preview->SetBackgroundStyle( wxBG_STYLE_PAINT );
    m_preview->Bind( wxEVT_PAINT, &PANEL_SETUP_RIGID_FLEX::onPreviewPaint, this );
    root->Add( m_preview, 0, wxLEFT | wxRIGHT | wxBOTTOM | wxEXPAND, 6 );

    buildRecordPage( m_book, _( "Regions" ), m_regions,
                     { _( "Name" ), _( "Type" ), _( "Regional Stack" ), _( "Outline" ), _( "ID" ) } );

    buildRecordPage( m_book, _( "Regional Stackup" ), m_stacks,
                     { _( "Name" ), _( "Kind" ), _( "Copper Layers" ), _( "Plies" ),
                       _( "Total (mm)" ), _( "Continuity" ) } );

    buildRecordPage( m_book, _( "Stiffeners" ), m_stiffeners,
                     { _( "ID" ), _( "Side" ), _( "Material" ), _( "Region" ),
                       _( "Thickness (mm)" ), _( "Adhesive" ), _( "Adhesive (mm)" ),
                       _( "Outline" ) } );

    buildRecordPage( m_book, _( "Coverlay" ), m_coverlays,
                     { _( "ID" ), _( "Side" ), _( "Material" ), _( "Region" ),
                       _( "Thickness (mm)" ), _( "Adhesive" ), _( "Adhesive (mm)" ),
                       _( "Registration (mm)" ), _( "Coverage / Openings" ) } );

    buildRecordPage( m_book, _( "Bends" ), m_bends,
                     { _( "Name" ), _( "Region" ), _( "Angle (°)" ), _( "Inner Radius (mm)" ),
                       _( "Fold Order" ), _( "Axis Start -> End (mm)" ), _( "Moving Side" ),
                       _( "Neutral Axis (mm)" ) } );

    root->Add( m_book, 1, wxEXPAND | wxLEFT | wxRIGHT, 6 );

    wxBoxSizer* actionBar = new wxBoxSizer( wxHORIZONTAL );

    m_btnAdd = new STD_BITMAP_BUTTON( this, wxID_ANY, wxNullBitmap );
    m_btnAdd->SetBitmap( KiBitmapBundle( BITMAPS::small_plus ) );
    m_btnAdd->SetToolTip( _( "Add entry to the active Rigid-Flex tab" ) );
    actionBar->Add( m_btnAdd, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4 );

    m_btnDelete = new STD_BITMAP_BUTTON( this, wxID_ANY, wxNullBitmap );
    m_btnDelete->SetBitmap( KiBitmapBundle( BITMAPS::small_trash ) );
    m_btnDelete->SetToolTip( _( "Delete selected entry" ) );
    actionBar->Add( m_btnDelete, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4 );

    m_btnEdit = new STD_BITMAP_BUTTON( this, wxID_ANY, wxNullBitmap );
    m_btnEdit->SetBitmap( KiBitmapBundle( BITMAPS::small_edit ) );
    m_btnEdit->SetToolTip( _( "Edit selected item properties" ) );
    actionBar->Add( m_btnEdit, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8 );

    m_btnStackLayers = new wxButton( this, wxID_ANY, _( "Edit Stack Layers..." ) );
    m_btnStackLayers->SetToolTip( _( "Edit ply stackup, copper mapping, and Z offsets for the selected regional stack" ) );
    actionBar->Add( m_btnStackLayers, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12 );

    m_validation = new wxStaticText( this, wxID_ANY, _( "No structural errors" ),
                                     wxDefaultPosition, wxDefaultSize,
                                     wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE );
    actionBar->Add( m_validation, 1, wxALIGN_CENTER_VERTICAL );

    root->Add( actionBar, 0, wxALL | wxEXPAND, 6 );
    SetSizerAndFit( root );

    if( m_board )
        m_stagedStructure = m_board->GetBoardStructure();

    syncGridsFromStructure();
    updateActionButtons();

    m_book->Bind( wxEVT_NOTEBOOK_PAGE_CHANGED, &PANEL_SETUP_RIGID_FLEX::onPageChanged, this );
    m_btnAdd->Bind( wxEVT_BUTTON, &PANEL_SETUP_RIGID_FLEX::onAdd, this );
    m_btnDelete->Bind( wxEVT_BUTTON, &PANEL_SETUP_RIGID_FLEX::onDelete, this );
    m_btnEdit->Bind( wxEVT_BUTTON, &PANEL_SETUP_RIGID_FLEX::onEditSelected, this );
    m_btnStackLayers->Bind( wxEVT_BUTTON,
                            [this]( wxCommandEvent& ) { editSelectedStackLayers(); } );
}


void PANEL_SETUP_RIGID_FLEX::buildRecordPage( wxNotebook* aBook, const wxString& aTitle,
                                              WX_GRID*& aGrid, const wxArrayString& aColumns )
{
    wxPanel*    page  = new wxPanel( aBook );
    wxBoxSizer* sizer = new wxBoxSizer( wxVERTICAL );

    aGrid = new WX_GRID( page, wxID_ANY );
    aGrid->CreateGrid( 0, static_cast<int>( aColumns.size() ) );
    aGrid->EnableDragRowSize( false );
    aGrid->SetRowLabelSize( 32 );
    aGrid->SetDefaultCellOverflow( false );

    for( size_t i = 0; i < aColumns.size(); ++i )
        aGrid->SetColLabelValue( static_cast<int>( i ), aColumns[i] );

    aGrid->Bind( wxEVT_GRID_CELL_CHANGED, &PANEL_SETUP_RIGID_FLEX::onCellChanged, this );
    aGrid->Bind( wxEVT_GRID_CELL_LEFT_DCLICK, &PANEL_SETUP_RIGID_FLEX::onCellDClick, this );
    aGrid->Bind( wxEVT_GRID_SELECT_CELL,
                 [this]( wxGridEvent& aEvent )
                 {
                     aEvent.Skip();
                     CallAfter( [this]() { updateActionButtons(); } );
                 } );

    sizer->Add( aGrid, 1, wxEXPAND | wxALL, 2 );
    page->SetSizer( sizer );
    aBook->AddPage( page, aTitle );
}


WX_GRID* PANEL_SETUP_RIGID_FLEX::currentGrid() const
{
    switch( m_book->GetSelection() )
    {
    case PAGE_REGIONS:    return m_regions;
    case PAGE_STACKS:     return m_stacks;
    case PAGE_STIFFENERS: return m_stiffeners;
    case PAGE_COVERLAYS:  return m_coverlays;
    default:              return m_bends;
    }
}


void PANEL_SETUP_RIGID_FLEX::updateActionButtons()
{
    const int      page   = m_book->GetSelection();
    WX_GRID*       grid   = currentGrid();
    const bool     hasRow = grid && grid->GetNumberRows() > 0 && grid->GetGridCursorRow() >= 0;

    m_btnDelete->Enable( hasRow );

    const bool canEditProps = hasRow && ( page == PAGE_REGIONS || page == PAGE_STACKS
                                          || page == PAGE_STIFFENERS || page == PAGE_BENDS );
    m_btnEdit->Enable( canEditProps );
    m_btnStackLayers->Enable( page == PAGE_STACKS && hasRow );
}


void PANEL_SETUP_RIGID_FLEX::onPageChanged( wxBookCtrlEvent& aEvent )
{
    updateActionButtons();
    aEvent.Skip();
}


void PANEL_SETUP_RIGID_FLEX::ResetPanel()
{
    if( m_board )
        m_stagedStructure = m_board->GetBoardStructure();
    else
        m_stagedStructure = BOARD_STRUCTURE();

    syncGridsFromStructure();
    markChanged();
    updateActionButtons();
}


wxString PANEL_SETUP_RIGID_FLEX::GetResetTooltip() const
{
    return _( "Revert unsaved Rigid-Flex structure edits to the board's current structure" );
}


void PANEL_SETUP_RIGID_FLEX::syncRecordsFromStructure()
{
    m_regionData.clear();
    m_stackData.clear();
    m_stiffenerData.clear();
    m_coverlayData.clear();
    m_bendData.clear();

    for( const auto& s : m_stagedStructure.stacks )
    {
        m_stackData.push_back( { wxString::FromUTF8( s.name ),
                                 s.kind == BOARD_STRUCTURE_STACK_KIND::FLEX ? _( "Flex" )
                                                                            : _( "Rigid" ),
                                 copperLayerNames( m_board, s ),
                                 wxString::Format( _( "%zu plies" ), s.layers.size() ),
                                 formatMm( BOARD_STRUCTURE::StackThicknessMm( s ), 4 ),
                                 wxString::FromUTF8( s.continuity_id ) } );
    }

    for( const auto& r : m_stagedStructure.regions )
    {
        const BOARD_STRUCTURE_STACK* stack = m_stagedStructure.StackForRegion( r );
        m_regionData.push_back(
                { wxString::FromUTF8( r.name ),
                  stack ? ( stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX ? _( "Flex" )
                                                                            : _( "Rigid" ) )
                        : _( "Unknown" ),
                  wxString::FromUTF8( r.stack_id ), polygonText( r.shape ),
                  wxString::FromUTF8( r.id ), wxEmptyString } );
    }

    for( const auto& s : m_stagedStructure.stiffeners )
    {
        m_stiffenerData.push_back(
                { wxString::FromUTF8( s.id ), s.top ? _( "Top" ) : _( "Bottom" ),
                  wxString::FromUTF8( s.material ),
                  wxString::Format( wxS( "%s | %s" ), wxString::FromUTF8( s.region_id ),
                                    polygonText( s.shape ) ),
                  wxString::Format( wxS( "%s; %.3f mm [%.3f..%.3f]; adhesive %.3f mm" ),
                                    wxString::FromUTF8( s.adhesive ), s.thickness_nm / 1e6,
                                    s.min_thickness_nm / 1e6, s.max_thickness_nm / 1e6,
                                    s.adhesive_thickness_nm / 1e6 ),
                  wxEmptyString } );
    }

    for( const auto& c : m_stagedStructure.coverlays )
    {
        m_coverlayData.push_back(
                { wxString::FromUTF8( c.id ), c.top ? _( "Top" ) : _( "Bottom" ),
                  wxString::FromUTF8( c.material ),
                  wxString::Format( wxS( "%s | %s" ), wxString::FromUTF8( c.region_id ),
                                    polygonText( c.coverage ) ),
                  wxString::Format( wxS( "%s; thickness %.3f mm; adhesive %.3f mm; registration %.3f mm" ),
                                    wxString::FromUTF8( c.adhesive ), c.thickness_nm / 1e6,
                                    c.adhesive_thickness_nm / 1e6,
                                    c.registration_tolerance_nm / 1e6 ),
                  wxEmptyString } );
    }

    for( const auto& b : m_stagedStructure.bends )
    {
        m_bendData.push_back(
                { wxString::FromUTF8( b.id ), wxString::FromUTF8( b.region_id ),
                  wxString::Format( wxS( "%.3f deg" ), b.angle_degrees ),
                  wxString::Format( wxS( "%.3f mm" ), b.inner_radius_mm ),
                  wxString::Format( wxS( "sequence %d; axis %.4f,%.4f -> %.4f,%.4f; side %s; neutral %.4f" ),
                                    b.sequence, b.start.x / 1e6, b.start.y / 1e6, b.end.x / 1e6,
                                    b.end.y / 1e6, b.moving_side_left ? "left" : "right",
                                    b.neutral_axis_offset_mm ),
                  wxEmptyString } );
    }
}


void PANEL_SETUP_RIGID_FLEX::syncGridsFromStructure()
{
    m_syncing = true;

    auto resetGrid = []( WX_GRID* aGrid, size_t aRows )
    {
        const int cursorRow = aGrid->GetGridCursorRow();
        const int cursorCol = aGrid->GetGridCursorCol();

        if( aGrid->GetNumberRows() > 0 )
            aGrid->DeleteRows( 0, aGrid->GetNumberRows() );

        if( aRows > 0 )
            aGrid->AppendRows( static_cast<int>( aRows ) );

        if( aRows > 0 && cursorRow >= 0 )
            aGrid->SetGridCursor( std::min( cursorRow, static_cast<int>( aRows ) - 1 ),
                                  std::max( 0, std::min( cursorCol, aGrid->GetNumberCols() - 1 ) ) );
    };

    wxArrayString stackNames;
    for( const auto& s : m_stagedStructure.stacks )
        stackNames.Add( wxString::FromUTF8( s.name ) );

    wxArrayString allRegionNames;
    wxArrayString flexRegionNames;
    for( const auto& r : m_stagedStructure.regions )
    {
        const wxString label = wxString::FromUTF8( r.name.empty() ? r.id : r.name );
        allRegionNames.Add( label );

        if( const auto* st = m_stagedStructure.StackForRegion( r );
            st && st->kind == BOARD_STRUCTURE_STACK_KIND::FLEX )
        {
            flexRegionNames.Add( label );
        }
    }

    auto regionDisplayName = [&]( const std::string& aId ) -> wxString
    {
        for( const auto& r : m_stagedStructure.regions )
            if( r.id == aId )
                return wxString::FromUTF8( r.name.empty() ? r.id : r.name );

        return wxString::FromUTF8( aId );
    };

    wxArrayString kindChoices;
    kindChoices.Add( _( "Rigid" ) );
    kindChoices.Add( _( "Flex" ) );

    wxArrayString sideChoices;
    sideChoices.Add( _( "Top" ) );
    sideChoices.Add( _( "Bottom" ) );

    wxArrayString moveSideChoices;
    moveSideChoices.Add( _( "Left" ) );
    moveSideChoices.Add( _( "Right" ) );

    // ---- Regions ----
    resetGrid( m_regions, m_stagedStructure.regions.size() );
    for( size_t i = 0; i < m_stagedStructure.regions.size(); ++i )
    {
        const int                     row   = static_cast<int>( i );
        const BOARD_STRUCTURE_REGION& r     = m_stagedStructure.regions[i];
        const BOARD_STRUCTURE_STACK*  stack = m_stagedStructure.StackForRegion( r );

        m_regions->SetCellValue( row, 0, wxString::FromUTF8( r.name ) );
        m_regions->SetCellValue( row, 1,
                                 stack ? ( stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX
                                                   ? _( "Flex" )
                                                   : _( "Rigid" ) )
                                       : _( "Unassigned" ) );
        m_regions->SetCellValue( row, 2,
                                 stack ? wxString::FromUTF8( stack->name )
                                       : wxString::FromUTF8( r.stack_id ) );
        m_regions->SetCellValue( row, 3, polygonSummary( r.shape ) );
        m_regions->SetCellValue( row, 4, wxString::FromUTF8( r.id ) );

        m_regions->SetReadOnly( row, 1 );
        m_regions->SetReadOnly( row, 3 );
        m_regions->SetReadOnly( row, 4 );

        if( !stackNames.empty() )
            m_regions->SetCellEditor( row, 2, new wxGridCellChoiceEditor( stackNames ) );
    }

    // ---- Regional Stackup ----
    resetGrid( m_stacks, m_stagedStructure.stacks.size() );
    for( size_t i = 0; i < m_stagedStructure.stacks.size(); ++i )
    {
        const int                    row = static_cast<int>( i );
        const BOARD_STRUCTURE_STACK& s   = m_stagedStructure.stacks[i];

        m_stacks->SetCellValue( row, 0, wxString::FromUTF8( s.name ) );
        m_stacks->SetCellValue( row, 1,
                                s.kind == BOARD_STRUCTURE_STACK_KIND::FLEX ? _( "Flex" )
                                                                           : _( "Rigid" ) );
        m_stacks->SetCellValue( row, 2, copperLayerNames( m_board, s ) );
        m_stacks->SetCellValue( row, 3, wxString::Format( _( "%zu plies" ), s.layers.size() ) );
        m_stacks->SetCellValue( row, 4, formatMm( BOARD_STRUCTURE::StackThicknessMm( s ), 3 ) );
        m_stacks->SetCellValue( row, 5, wxString::FromUTF8( s.continuity_id ) );

        m_stacks->SetCellEditor( row, 1, new wxGridCellChoiceEditor( kindChoices ) );
        m_stacks->SetReadOnly( row, 2 );
        m_stacks->SetReadOnly( row, 3 );
        m_stacks->SetReadOnly( row, 4 );
        m_stacks->SetCellAlignment( row, 4, wxALIGN_RIGHT, wxALIGN_CENTER );
    }

    // ---- Stiffeners ----
    resetGrid( m_stiffeners, m_stagedStructure.stiffeners.size() );
    for( size_t i = 0; i < m_stagedStructure.stiffeners.size(); ++i )
    {
        const int                        row = static_cast<int>( i );
        const BOARD_STRUCTURE_STIFFENER& s   = m_stagedStructure.stiffeners[i];

        m_stiffeners->SetCellValue( row, 0, wxString::FromUTF8( s.id ) );
        m_stiffeners->SetCellValue( row, 1, s.top ? _( "Top" ) : _( "Bottom" ) );
        m_stiffeners->SetCellValue( row, 2, wxString::FromUTF8( s.material ) );
        m_stiffeners->SetCellValue( row, 3, regionDisplayName( s.region_id ) );
        m_stiffeners->SetCellValue( row, 4, formatNmAsMm( s.thickness_nm, 3 ) );
        m_stiffeners->SetCellValue( row, 5, wxString::FromUTF8( s.adhesive ) );
        m_stiffeners->SetCellValue( row, 6, formatNmAsMm( s.adhesive_thickness_nm, 3 ) );
        m_stiffeners->SetCellValue( row, 7, polygonSummary( s.shape, false ) );

        m_stiffeners->SetReadOnly( row, 0 );
        m_stiffeners->SetCellEditor( row, 1, new wxGridCellChoiceEditor( sideChoices ) );
        if( !allRegionNames.empty() )
            m_stiffeners->SetCellEditor( row, 3, new wxGridCellChoiceEditor( allRegionNames ) );
        m_stiffeners->SetCellAlignment( row, 4, wxALIGN_RIGHT, wxALIGN_CENTER );
        m_stiffeners->SetCellAlignment( row, 6, wxALIGN_RIGHT, wxALIGN_CENTER );
        m_stiffeners->SetReadOnly( row, 7 );
    }

    // ---- Coverlays ----
    resetGrid( m_coverlays, m_stagedStructure.coverlays.size() );
    for( size_t i = 0; i < m_stagedStructure.coverlays.size(); ++i )
    {
        const int                       row = static_cast<int>( i );
        const BOARD_STRUCTURE_COVERLAY& c   = m_stagedStructure.coverlays[i];

        m_coverlays->SetCellValue( row, 0, wxString::FromUTF8( c.id ) );
        m_coverlays->SetCellValue( row, 1, c.top ? _( "Top" ) : _( "Bottom" ) );
        m_coverlays->SetCellValue( row, 2, wxString::FromUTF8( c.material ) );
        m_coverlays->SetCellValue( row, 3, regionDisplayName( c.region_id ) );
        m_coverlays->SetCellValue( row, 4, formatNmAsMm( c.thickness_nm, 3 ) );
        m_coverlays->SetCellValue( row, 5, wxString::FromUTF8( c.adhesive ) );
        m_coverlays->SetCellValue( row, 6, formatNmAsMm( c.adhesive_thickness_nm, 3 ) );
        m_coverlays->SetCellValue( row, 7, formatNmAsMm( c.registration_tolerance_nm, 3 ) );
        m_coverlays->SetCellValue(
                row, 8,
                wxString::Format( _( "%s, %s" ), polygonSummary( c.coverage, false ),
                                  c.openings.empty()        ? _( "no openings" )
                                  : c.openings.size() == 1 ? _( "1 opening" )
                                                           : wxString::Format( _( "%zu openings" ),
                                                                               c.openings.size() ) ) );

        m_coverlays->SetReadOnly( row, 0 );
        m_coverlays->SetCellEditor( row, 1, new wxGridCellChoiceEditor( sideChoices ) );
        if( !allRegionNames.empty() )
            m_coverlays->SetCellEditor( row, 3, new wxGridCellChoiceEditor( allRegionNames ) );
        m_coverlays->SetCellAlignment( row, 4, wxALIGN_RIGHT, wxALIGN_CENTER );
        m_coverlays->SetCellAlignment( row, 6, wxALIGN_RIGHT, wxALIGN_CENTER );
        m_coverlays->SetCellAlignment( row, 7, wxALIGN_RIGHT, wxALIGN_CENTER );
        m_coverlays->SetReadOnly( row, 8 );
    }

    // ---- Bends ----
    resetGrid( m_bends, m_stagedStructure.bends.size() );
    for( size_t i = 0; i < m_stagedStructure.bends.size(); ++i )
    {
        const int                   row = static_cast<int>( i );
        const BOARD_STRUCTURE_BEND& b   = m_stagedStructure.bends[i];

        m_bends->SetCellValue( row, 0, wxString::FromUTF8( b.id ) );
        m_bends->SetCellValue( row, 1, regionDisplayName( b.region_id ) );
        m_bends->SetCellValue( row, 2, formatMm( b.angle_degrees, 2 ) );
        m_bends->SetCellValue( row, 3, formatMm( b.inner_radius_mm, 3 ) );
        m_bends->SetCellValue( row, 4, wxString::Format( wxS( "%d" ), b.sequence ) );
        m_bends->SetCellValue( row, 5,
                               wxString::Format( wxS( "%.3f,%.3f -> %.3f,%.3f" ),
                                                 b.start.x / 1e6, b.start.y / 1e6,
                                                 b.end.x / 1e6, b.end.y / 1e6 ) );
        m_bends->SetCellValue( row, 6, b.moving_side_left ? _( "Left" ) : _( "Right" ) );
        m_bends->SetCellValue( row, 7,
                               b.neutral_axis_offset_mm < 0
                                       ? _( "auto (t/2)" )
                                       : formatMm( b.neutral_axis_offset_mm, 4 ) );

        if( !flexRegionNames.empty() )
            m_bends->SetCellEditor( row, 1, new wxGridCellChoiceEditor( flexRegionNames ) );
        m_bends->SetCellAlignment( row, 2, wxALIGN_RIGHT, wxALIGN_CENTER );
        m_bends->SetCellAlignment( row, 3, wxALIGN_RIGHT, wxALIGN_CENTER );
        m_bends->SetCellAlignment( row, 4, wxALIGN_RIGHT, wxALIGN_CENTER );
        m_bends->SetCellEditor( row, 6, new wxGridCellChoiceEditor( moveSideChoices ) );
        m_bends->SetCellAlignment( row, 7, wxALIGN_RIGHT, wxALIGN_CENTER );
    }

    for( WX_GRID* grid : { m_regions, m_stacks, m_stiffeners, m_coverlays, m_bends } )
    {
        grid->AutoSizeColumns( false );

        for( int col = 0; col < grid->GetNumberCols(); ++col )
            grid->SetColSize( col, std::clamp( grid->GetColSize( col ) + 20, 75, 360 ) );
    }

    syncRecordsFromStructure();
    m_syncing = false;
}


void PANEL_SETUP_RIGID_FLEX::editSelectedStackLayers()
{
    if( m_book->GetSelection() != PAGE_STACKS )
        return;

    const int row = m_stacks->GetGridCursorRow();

    if( row < 0 || row >= static_cast<int>( m_stagedStructure.stacks.size() ) )
        return;

    STACK_LAYERS_DIALOG dialog( this, m_board, m_stagedStructure.stacks[row] );

    if( dialog.ShowModal() == wxID_OK )
    {
        syncGridsFromStructure();
        markChanged();
    }
}


void PANEL_SETUP_RIGID_FLEX::editSelectedFeature()
{
    const int page = m_book->GetSelection();

    if( page == PAGE_STACKS )
    {
        editSelectedStackLayers();
        return;
    }

    WX_GRID*  grid = currentGrid();
    const int row  = grid ? grid->GetGridCursorRow() : -1;

    if( row < 0 )
        return;

    int category = -1;

    if( page == PAGE_REGIONS && row < static_cast<int>( m_stagedStructure.regions.size() ) )
        category = 0;
    else if( page == PAGE_STIFFENERS
             && row < static_cast<int>( m_stagedStructure.stiffeners.size() ) )
        category = 2;
    else if( page == PAGE_BENDS && row < static_cast<int>( m_stagedStructure.bends.size() ) )
        category = 3;

    if( category < 0 )
        return;

    if( EditStructureFeatureProperties( m_frame ? static_cast<wxWindow*>( m_frame )
                                                : static_cast<wxWindow*>( this ),
                                        m_stagedStructure, category, static_cast<size_t>( row ) ) )
    {
        syncGridsFromStructure();
        markChanged();
        updateActionButtons();
    }
}


void PANEL_SETUP_RIGID_FLEX::onEditSelected( wxCommandEvent& )
{
    editSelectedFeature();
}


void PANEL_SETUP_RIGID_FLEX::onCellDClick( wxGridEvent& aEvent )
{
    const int page = m_book->GetSelection();
    WX_GRID*  grid = currentGrid();

    if( page == PAGE_STACKS && grid == m_stacks
        && ( aEvent.GetCol() == 2 || aEvent.GetCol() == 3 || aEvent.GetCol() == 4 ) )
    {
        m_stacks->SetGridCursor( aEvent.GetRow(), aEvent.GetCol() );
        editSelectedStackLayers();
        return;
    }

    if( page == PAGE_REGIONS && aEvent.GetCol() == 3 )
    {
        m_regions->SetGridCursor( aEvent.GetRow(), aEvent.GetCol() );
        editSelectedFeature();
        return;
    }

    aEvent.Skip();
}


void PANEL_SETUP_RIGID_FLEX::onAdd( wxCommandEvent& )
{
    const int page = m_book->GetSelection();

    if( page == PAGE_STACKS )
    {
        const wxString       choices[] = { _( "Rigid" ), _( "Flex" ) };
        wxSingleChoiceDialog kindDialog( this, _( "Choose the regional stack type:" ),
                                         _( "Add Regional Stack" ), 2, choices );

        if( kindDialog.ShowModal() != wxID_OK )
            return;

        const BOARD_STRUCTURE_STACK_KIND kind = kindDialog.GetSelection() == 1
                                                        ? BOARD_STRUCTURE_STACK_KIND::FLEX
                                                        : BOARD_STRUCTURE_STACK_KIND::RIGID;
        std::string stackId;

        if( !ChooseStructureStack( m_frame, m_stagedStructure, kind, stackId, true ) )
            return;
    }
    else if( page == PAGE_REGIONS )
    {
        std::set<std::string> used;
        for( const auto& r : m_stagedStructure.regions )
            used.insert( r.id );

        BOARD_STRUCTURE_REGION r;
        r.id   = uniqueId( used, "region-" );
        r.name = wxString::Format( _( "Region %zu" ), m_stagedStructure.regions.size() + 1 )
                         .ToUTF8()
                         .data();

        if( !m_stagedStructure.stacks.empty() )
            r.stack_id = m_stagedStructure.stacks.front().id;

        r.shape.outline = { VECTOR2I( 0, 0 ), VECTOR2I( 10000000, 0 ),
                            VECTOR2I( 10000000, 10000000 ), VECTOR2I( 0, 10000000 ) };
        m_stagedStructure.regions.push_back( std::move( r ) );
    }
    else if( page == PAGE_STIFFENERS )
    {
        std::set<std::string> used;
        for( const auto& s : m_stagedStructure.stiffeners )
            used.insert( s.id );

        BOARD_STRUCTURE_STIFFENER s;
        s.id                    = uniqueId( used, "stiffener-" );
        s.material              = "FR4";
        s.adhesive              = "Acrylic";
        s.thickness_nm          = 200000;
        s.min_thickness_nm      = 200000;
        s.max_thickness_nm      = 200000;
        s.adhesive_thickness_nm = 25000;
        s.shape.outline         = { VECTOR2I( 0, 0 ), VECTOR2I( 5000000, 0 ),
                                    VECTOR2I( 5000000, 5000000 ), VECTOR2I( 0, 5000000 ) };

        if( !m_stagedStructure.regions.empty() )
        {
            s.region_id = m_stagedStructure.regions.front().id;
            s.shape     = m_stagedStructure.regions.front().shape;
        }

        m_stagedStructure.stiffeners.push_back( std::move( s ) );
    }
    else if( page == PAGE_COVERLAYS )
    {
        std::set<std::string> used;
        for( const auto& c : m_stagedStructure.coverlays )
            used.insert( c.id );

        BOARD_STRUCTURE_COVERLAY c;
        c.id                        = uniqueId( used, "coverlay-" );
        c.material                  = "Polyimide";
        c.thickness_nm              = 25000;
        c.adhesive                  = "Acrylic";
        c.adhesive_thickness_nm     = 25000;
        c.registration_tolerance_nm = 75000;
        c.coverage.outline          = { VECTOR2I( 0, 0 ), VECTOR2I( 5000000, 0 ),
                                        VECTOR2I( 5000000, 5000000 ), VECTOR2I( 0, 5000000 ) };

        for( const auto& region : m_stagedStructure.regions )
        {
            if( const auto* st = m_stagedStructure.StackForRegion( region );
                st && st->kind == BOARD_STRUCTURE_STACK_KIND::FLEX )
            {
                c.region_id = region.id;
                c.coverage  = region.shape;
                break;
            }
        }

        if( c.region_id.empty() && !m_stagedStructure.regions.empty() )
        {
            c.region_id = m_stagedStructure.regions.front().id;
            c.coverage  = m_stagedStructure.regions.front().shape;
        }

        m_stagedStructure.coverlays.push_back( std::move( c ) );
    }
    else
    {
        std::set<std::string> used;
        for( const auto& b : m_stagedStructure.bends )
            used.insert( b.id );

        BOARD_STRUCTURE_BEND b;
        b.id              = uniqueId( used, "B" );
        b.start           = VECTOR2I( 0, 0 );
        b.end             = VECTOR2I( 0, 10000000 );
        b.angle_degrees   = 90.0;
        b.inner_radius_mm = 1.0;
        b.sequence        = static_cast<int>( m_stagedStructure.bends.size() );

        for( const auto& region : m_stagedStructure.regions )
        {
            if( const auto* stack = m_stagedStructure.StackForRegion( region );
                stack && stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX )
            {
                b.region_id = region.id;
                break;
            }
        }

        m_stagedStructure.bends.push_back( std::move( b ) );
    }

    syncGridsFromStructure();

    if( WX_GRID* grid = currentGrid(); grid && grid->GetNumberRows() > 0 )
        grid->SetGridCursor( grid->GetNumberRows() - 1, 0 );

    markChanged();
    updateActionButtons();
}


void PANEL_SETUP_RIGID_FLEX::onDelete( wxCommandEvent& )
{
    WX_GRID*  grid = currentGrid();
    const int row  = grid ? grid->GetGridCursorRow() : -1;

    if( row < 0 )
        return;

    const int page = m_book->GetSelection();

    if( page == PAGE_REGIONS && row < static_cast<int>( m_stagedStructure.regions.size() ) )
        m_stagedStructure.regions.erase( m_stagedStructure.regions.begin() + row );
    else if( page == PAGE_STACKS && row < static_cast<int>( m_stagedStructure.stacks.size() ) )
        m_stagedStructure.stacks.erase( m_stagedStructure.stacks.begin() + row );
    else if( page == PAGE_STIFFENERS
             && row < static_cast<int>( m_stagedStructure.stiffeners.size() ) )
        m_stagedStructure.stiffeners.erase( m_stagedStructure.stiffeners.begin() + row );
    else if( page == PAGE_COVERLAYS
             && row < static_cast<int>( m_stagedStructure.coverlays.size() ) )
        m_stagedStructure.coverlays.erase( m_stagedStructure.coverlays.begin() + row );
    else if( page == PAGE_BENDS && row < static_cast<int>( m_stagedStructure.bends.size() ) )
        m_stagedStructure.bends.erase( m_stagedStructure.bends.begin() + row );
    else
        return;

    syncGridsFromStructure();
    markChanged();
    updateActionButtons();
}


void PANEL_SETUP_RIGID_FLEX::onCellChanged( wxGridEvent& aEvent )
{
    if( m_syncing )
    {
        aEvent.Skip();
        return;
    }

    WX_GRID*  eventGrid = dynamic_cast<WX_GRID*>( aEvent.GetEventObject() );
    const int row       = aEvent.GetRow();
    const int col       = aEvent.GetCol();

    if( !eventGrid || row < 0 )
    {
        aEvent.Skip();
        return;
    }

    const wxString value = eventGrid->GetCellValue( row, col ).Trim( true ).Trim( false );

    auto resolveRegionId = [&]( const wxString& aNameOrId ) -> std::string
    {
        const std::string raw = aNameOrId.ToUTF8().data();

        for( const auto& r : m_stagedStructure.regions )
            if( r.id == raw || r.name == raw )
                return r.id;

        return raw;
    };

    if( eventGrid == m_regions && row < static_cast<int>( m_stagedStructure.regions.size() ) )
    {
        auto& region = m_stagedStructure.regions[row];

        if( col == 0 )
        {
            region.name = value.ToUTF8().data();
        }
        else if( col == 2 )
        {
            const std::string chosen = value.ToUTF8().data();
            region.stack_id          = chosen;

            for( const auto& stack : m_stagedStructure.stacks )
            {
                if( stack.name == chosen || stack.id == chosen )
                {
                    region.stack_id = stack.id;
                    break;
                }
            }
        }

        syncGridsFromStructure();
    }
    else if( eventGrid == m_stacks && row < static_cast<int>( m_stagedStructure.stacks.size() ) )
    {
        auto& stack = m_stagedStructure.stacks[row];

        if( col == 0 )
            stack.name = value.ToUTF8().data();
        else if( col == 1 )
            stack.kind = value.CmpNoCase( _( "Flex" ) ) == 0 ? BOARD_STRUCTURE_STACK_KIND::FLEX
                                                             : BOARD_STRUCTURE_STACK_KIND::RIGID;
        else if( col == 5 )
            stack.continuity_id = value.ToUTF8().data();

        // Keep Regions tab stack dropdown and derived types synchronized.
        syncGridsFromStructure();
    }
    else if( eventGrid == m_stiffeners
             && row < static_cast<int>( m_stagedStructure.stiffeners.size() ) )
    {
        auto& item = m_stagedStructure.stiffeners[row];

        if( col == 1 )
            item.top = value.CmpNoCase( _( "Bottom" ) ) != 0;
        else if( col == 2 )
            item.material = value.ToUTF8().data();
        else if( col == 3 )
            item.region_id = resolveRegionId( value );
        else if( col == 4 )
        {
            double mmVal = 0.0;
            if( strictDouble( value, mmVal ) && mmVal > 0.0 )
            {
                const int64_t nm      = static_cast<int64_t>( std::llround( mmVal * 1e6 ) );
                item.thickness_nm     = nm;
                item.min_thickness_nm = nm;
                item.max_thickness_nm = nm;
            }
            else
            {
                syncGridsFromStructure();
            }
        }
        else if( col == 5 )
            item.adhesive = value.ToUTF8().data();
        else if( col == 6 )
        {
            double mmVal = 0.0;
            if( strictDouble( value, mmVal ) && mmVal >= 0.0 )
                item.adhesive_thickness_nm = static_cast<int64_t>( std::llround( mmVal * 1e6 ) );
            else
                syncGridsFromStructure();
        }

        syncRecordsFromStructure();
    }
    else if( eventGrid == m_coverlays
             && row < static_cast<int>( m_stagedStructure.coverlays.size() ) )
    {
        auto& item = m_stagedStructure.coverlays[row];

        if( col == 1 )
            item.top = value.CmpNoCase( _( "Bottom" ) ) != 0;
        else if( col == 2 )
            item.material = value.ToUTF8().data();
        else if( col == 3 )
            item.region_id = resolveRegionId( value );
        else if( col == 4 )
        {
            double mmVal = 0.0;
            if( strictDouble( value, mmVal ) && mmVal > 0.0 )
                item.thickness_nm = static_cast<int64_t>( std::llround( mmVal * 1e6 ) );
            else
                syncGridsFromStructure();
        }
        else if( col == 5 )
            item.adhesive = value.ToUTF8().data();
        else if( col == 6 )
        {
            double mmVal = 0.0;
            if( strictDouble( value, mmVal ) && mmVal >= 0.0 )
                item.adhesive_thickness_nm = static_cast<int64_t>( std::llround( mmVal * 1e6 ) );
            else
                syncGridsFromStructure();
        }
        else if( col == 7 )
        {
            double mmVal = 0.0;
            if( strictDouble( value, mmVal ) && mmVal >= 0.0 )
                item.registration_tolerance_nm =
                        static_cast<int64_t>( std::llround( mmVal * 1e6 ) );
            else
                syncGridsFromStructure();
        }

        syncRecordsFromStructure();
    }
    else if( eventGrid == m_bends && row < static_cast<int>( m_stagedStructure.bends.size() ) )
    {
        auto& bend = m_stagedStructure.bends[row];

        if( col == 0 )
        {
            if( !value.empty() )
                bend.id = value.ToUTF8().data();
            else
                syncGridsFromStructure();
        }
        else if( col == 1 )
        {
            bend.region_id = resolveRegionId( value );
        }
        else if( col == 2 )
        {
            double angle = 0.0;
            if( strictDouble( value, angle ) && std::abs( angle ) <= 360.0 )
                bend.angle_degrees = angle;
            else
                syncGridsFromStructure();
        }
        else if( col == 3 )
        {
            double radius = 0.0;
            if( strictDouble( value, radius ) && radius > 0.0 )
                bend.inner_radius_mm = radius;
            else
                syncGridsFromStructure();
        }
        else if( col == 4 )
        {
            long seq = 0;
            if( value.ToLong( &seq ) && seq >= 0 )
                bend.sequence = static_cast<int>( seq );
            else
                syncGridsFromStructure();
        }
        else if( col == 5 )
        {
            double x1 = 0, y1 = 0, x2 = 0, y2 = 0;
            if( sscanf( value.ToUTF8().data(), " %lf , %lf -> %lf , %lf", &x1, &y1, &x2, &y2 ) == 4
                && std::isfinite( x1 ) && std::isfinite( y1 ) && std::isfinite( x2 )
                && std::isfinite( y2 ) )
            {
                bend.start = VECTOR2I( KiROUND( x1 * 1e6 ), KiROUND( y1 * 1e6 ) );
                bend.end   = VECTOR2I( KiROUND( x2 * 1e6 ), KiROUND( y2 * 1e6 ) );
            }
            else
            {
                syncGridsFromStructure();
            }
        }
        else if( col == 6 )
        {
            bend.moving_side_left = value.CmpNoCase( _( "Right" ) ) != 0;
        }
        else if( col == 7 )
        {
            if( value.Lower().StartsWith( wxS( "auto" ) ) || value.empty() )
            {
                bend.neutral_axis_offset_mm = -1.0;
            }
            else
            {
                double neutral = 0.0;
                if( strictDouble( value, neutral ) )
                    bend.neutral_axis_offset_mm = neutral < 0.0 ? -1.0 : neutral;
                else
                    syncGridsFromStructure();
            }
        }

        syncRecordsFromStructure();
    }

    markChanged();
    aEvent.Skip();
}


void PANEL_SETUP_RIGID_FLEX::markChanged()
{
    wxString error;
    validateStructure( &error );

    if( error.empty() )
    {
        m_validation->SetForegroundColour( wxSystemSettings::GetColour( wxSYS_COLOUR_GRAYTEXT ) );
        m_validation->SetLabel( _( "No structural errors" ) );
        m_validation->SetToolTip( wxEmptyString );
    }
    else
    {
        const wxColour bg     = GetBackgroundColour();
        const bool     dark   = isDarkColour( bg );
        const wxColour errCol = dark ? wxColour( 255, 115, 115 ) : wxColour( 185, 28, 28 );
        m_validation->SetForegroundColour( errCol );
        m_validation->SetLabel( error );
        m_validation->SetToolTip( error );
    }

    m_validation->Refresh();
    m_preview->Refresh();
}


void PANEL_SETUP_RIGID_FLEX::onPreviewPaint( wxPaintEvent& )
{
    wxAutoBufferedPaintDC dc( m_preview );
    const wxSize          size   = m_preview->GetClientSize();
    const wxColour        bg     = wxSystemSettings::GetColour( wxSYS_COLOUR_WINDOW );
    const bool            dark   = isDarkColour( bg );
    const wxColour        fg     = wxSystemSettings::GetColour( wxSYS_COLOUR_WINDOWTEXT );
    const wxColour        subFg  = wxSystemSettings::GetColour( wxSYS_COLOUR_GRAYTEXT );
    const wxColour        border = wxSystemSettings::GetColour( wxSYS_COLOUR_BTNSHADOW );
    const wxColour        rigidFill( 150, 110, 60 );
    const wxColour        flexFill( 60, 140, 175 );
    const wxColour        bendInk   = dark ? wxColour( 255, 225, 65 ) : wxColour( 145, 92, 0 );
    const wxColour        copperInk = dark ? wxColour( 235, 165, 95 ) : wxColour( 150, 75, 15 );

    dc.SetBackground( wxBrush( bg ) );
    dc.Clear();

    dc.SetPen( wxPen( border, 1 ) );
    dc.SetBrush( *wxTRANSPARENT_BRUSH );
    dc.DrawRectangle( 0, 0, size.x, size.y );

    const BOARD_STRUCTURE& st = m_stagedStructure;
    dc.SetFont( wxFont( wxFontInfo( 8 ) ) );

    if( st.Empty() )
    {
        dc.SetTextForeground( subFg );
        dc.DrawText(
                _( "No rigid-flex structure defined yet. Add a regional stack or draw a stackup boundary in the PCB Editor." ),
                14, size.y / 2 - dc.GetCharHeight() / 2 );
        return;
    }

    // ---- Planform (left): regions filled by kind, bends, stiffeners, coverlay ----
    const int planW = std::max( 200, size.x * 2 / 5 );
    int       minX = 0, minY = 0, maxX = 1, maxY = 1;
    bool      havePoint = false;

    auto visit = [&]( const VECTOR2I& p )
    {
        if( !havePoint )
        {
            minX = maxX = p.x;
            minY = maxY = p.y;
            havePoint   = true;
        }
        else
        {
            minX = std::min( minX, p.x );
            minY = std::min( minY, p.y );
            maxX = std::max( maxX, p.x );
            maxY = std::max( maxY, p.y );
        }
    };

    for( const auto& r : st.regions )
        for( const auto& p : r.shape.outline )
            visit( p );

    const double scale = std::max( 1e-12,
                                   std::min( ( planW - 32.0 ) / std::max( 1, maxX - minX ),
                                             ( size.y - 54.0 ) / std::max( 1, maxY - minY ) ) );

    auto map = [&]( const VECTOR2I& p )
    {
        return wxPoint( 16 + KiROUND( ( p.x - minX ) * scale ),
                        18 + KiROUND( ( p.y - minY ) * scale ) );
    };

    auto drawPoly = [&]( const std::vector<VECTOR2I>& pts )
    {
        if( pts.size() < 3 )
            return;

        std::vector<wxPoint> mapped;
        mapped.reserve( pts.size() );
        for( const auto& p : pts )
            mapped.push_back( map( p ) );

        dc.DrawPolygon( static_cast<int>( mapped.size() ), mapped.data() );
    };

    dc.SetClippingRegion( 2, 2, std::max( 1, planW - 4 ), std::max( 1, size.y - 4 ) );

    dc.SetPen( wxPen( dark ? wxColour( 220, 220, 220 ) : wxColour( 55, 55, 55 ), 1 ) );
    for( const auto& r : st.regions )
    {
        const auto* stack = st.StackForRegion( r );
        const bool  flex  = stack && stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX;
        dc.SetBrush( wxBrush( flex ? flexFill : rigidFill ) );
        drawPoly( r.shape.outline );
    }

    dc.SetBrush( *wxTRANSPARENT_BRUSH );
    dc.SetPen( wxPen( wxColour( 220, 155, 25 ), 1, wxPENSTYLE_SHORT_DASH ) );
    for( const auto& c : st.coverlays )
        drawPoly( c.coverage.outline );

    dc.SetPen( wxPen( dark ? wxColour( 110, 220, 110 ) : wxColour( 30, 140, 50 ), 2 ) );
    for( const auto& c : st.coverlays )
        for( const auto& o : c.openings )
            drawPoly( o.outline );

    dc.SetPen( wxPen( dark ? wxColour( 200, 120, 230 ) : wxColour( 135, 55, 175 ), 2 ) );
    for( const auto& s : st.stiffeners )
        drawPoly( s.shape.outline );

    for( const auto& b : st.bends )
    {
        BOARD_STRUCTURE_POLYGON strip;
        if( st.BendStrip( b, strip ) )
        {
            dc.SetPen( *wxTRANSPARENT_PEN );
            dc.SetBrush( wxBrush( wxColour( 245, 210, 40, 120 ) ) );
            drawPoly( strip.outline );
        }

        dc.SetPen( wxPen( bendInk, 2 ) );
        dc.DrawLine( map( b.start ), map( b.end ) );
        dc.SetTextForeground( bendInk );
        const wxPoint lblPos = map( b.start ) + wxPoint( -10, 2 );
        dc.DrawText( wxString::Format( wxS( "%s %+.0f\u00B0" ), wxString::FromUTF8( b.id ),
                                       b.angle_degrees ),
                     std::max( 6, lblPos.x ), std::max( 4, lblPos.y ) );
    }

    dc.SetTextForeground( subFg );
    dc.DrawText( _( "Planform: rigid / flex regions, bends, stiffeners, coverlay" ), 14,
                 size.y - dc.GetCharHeight() - 6 );
    dc.DestroyClippingRegion();

    // Subtle vertical divider between planform and cross-section.
    dc.SetPen( wxPen( border, 1 ) );
    dc.DrawLine( planW + 8, 8, planW + 8, size.y - 8 );

    // ---- Multi-zone cross-section (right): every sub-stack on a shared Z axis ----
    struct PLY
    {
        const BOARD_STRUCTURE_MATERIAL* m;
        int64_t                         z;
        int                             cu;
    };
    struct COLUMN
    {
        wxString         title;
        wxString         subtitle;
        std::vector<PLY> plies;
    };

    std::vector<COLUMN>                   columns;
    std::vector<BOARD_STRUCTURE_MATERIAL> extraMaterials;
    extraMaterials.reserve( st.stiffeners.size() * 2 + st.coverlays.size() * 2 + 8 );

    auto stackColumn = [&]( const BOARD_STRUCTURE_STACK& aStack, const wxString& aTitle )
    {
        COLUMN column{ aTitle,
                       wxString::Format( wxS( "%s %.3f mm" ),
                                         aStack.kind == BOARD_STRUCTURE_STACK_KIND::FLEX
                                                 ? _( "Flex" )
                                                 : _( "Rigid" ),
                                         BOARD_STRUCTURE::StackThicknessMm( aStack ) ),
                       {} };

        for( const auto& l : aStack.layers )
            for( const auto& m : aStack.materials )
                if( m.id == l.material_id )
                    column.plies.push_back( { &m, l.z_offset_nm, l.global_copper_layer } );

        return column;
    };

    for( const auto& stack : st.stacks )
    {
        COLUMN  column = stackColumn( stack, wxString::FromUTF8( stack.name ) );
        int64_t lo = 0, hi = 0, added = 0;

        for( const PLY& p : column.plies )
        {
            lo = std::min( lo, p.z );
            hi = std::max( hi, p.z + p.m->thickness_nm );
        }

        for( bool top : { true, false } )
        {
            for( const auto& c : st.coverlays )
            {
                bool onStack = false;
                for( const auto& r : st.regions )
                    if( r.id == c.region_id && r.stack_id == stack.id )
                        onStack = true;

                if( !onStack || c.top != top )
                    continue;

                BOARD_STRUCTURE_MATERIAL film;
                film.category     = "coverlay";
                film.material     = c.material;
                film.thickness_nm = c.thickness_nm + c.adhesive_thickness_nm;
                extraMaterials.push_back( film );
                column.plies.push_back(
                        { &extraMaterials.back(), top ? hi : lo - film.thickness_nm, -1 } );
                added += film.thickness_nm;
                break;
            }
        }

        if( added > 0 )
        {
            column.subtitle += wxString::Format( wxS( "\n+ coverlay = %.3f mm" ),
                                                 BOARD_STRUCTURE::StackThicknessMm( stack )
                                                         + added * 1e-6 );
        }

        columns.push_back( std::move( column ) );
    }

    for( const auto& s : st.stiffeners )
    {
        const BOARD_STRUCTURE_STACK* parent = nullptr;

        for( const auto& r : st.regions )
            if( r.id == s.region_id )
                parent = st.StackForRegion( r );

        if( !parent )
            continue;

        COLUMN  column = stackColumn( *parent, wxString::FromUTF8( s.id ) );
        int64_t lo = 0, hi = 0;

        for( const PLY& p : column.plies )
        {
            lo = std::min( lo, p.z );
            hi = std::max( hi, p.z + p.m->thickness_nm );
        }

        BOARD_STRUCTURE_MATERIAL adhesive;
        adhesive.category     = "adhesive";
        adhesive.material     = s.adhesive;
        adhesive.thickness_nm = s.adhesive_thickness_nm;

        BOARD_STRUCTURE_MATERIAL plate;
        plate.category     = "stiffener";
        plate.material     = s.material;
        plate.thickness_nm = s.thickness_nm;

        extraMaterials.push_back( adhesive );
        const BOARD_STRUCTURE_MATERIAL* a = &extraMaterials.back();
        extraMaterials.push_back( plate );
        const BOARD_STRUCTURE_MATERIAL* b = &extraMaterials.back();

        if( s.top )
        {
            column.plies.push_back( { a, hi, -1 } );
            column.plies.push_back( { b, hi + s.adhesive_thickness_nm, -1 } );
        }
        else
        {
            column.plies.push_back( { a, lo - s.adhesive_thickness_nm, -1 } );
            column.plies.push_back( { b, lo - s.adhesive_thickness_nm - s.thickness_nm, -1 } );
        }

        column.subtitle = wxString::Format( wxS( "%s\n+ %s %.2f mm" ), column.subtitle,
                                            wxString::FromUTF8( s.material ).BeforeFirst( ' ' ),
                                            s.thickness_nm * 1e-6 );
        columns.push_back( std::move( column ) );
    }

    int64_t zMin = 0, zMax = 0;
    for( const COLUMN& c : columns )
        for( const PLY& p : c.plies )
        {
            zMin = std::min( zMin, p.z );
            zMax = std::max( zMax, p.z + p.m->thickness_nm );
        }

    if( columns.empty() || zMax <= zMin )
        return;

    const int    left    = planW + 24;
    const int    top     = 22;
    const int    bottom  = size.y - 52;
    const int    rightPad = 68;
    const int    availW  = std::max( 80, size.x - left - rightPad );
    const int    colStep = std::max( 56, availW / static_cast<int>( columns.size() ) );
    const int    colW    = std::clamp( colStep - 16, 36, 110 );
    const double zs      = ( bottom - top ) / double( zMax - zMin );

    auto yOf = [&]( int64_t z ) { return top + KiROUND( ( zMax - z ) * zs ); };

    dc.SetTextForeground( fg );
    dc.DrawText( _( "Multi-zone cross-section (shared Z datum, to scale)" ), left, 4 );

    // Z = 0 datum: the common flex core centre.
    dc.SetPen( wxPen( border, 1, wxPENSTYLE_DOT ) );
    dc.DrawLine( left - 6, yOf( 0 ), left + static_cast<int>( columns.size() ) * colStep - 10,
                 yOf( 0 ) );

    for( size_t i = 0; i < columns.size(); ++i )
    {
        const int x = left + static_cast<int>( i ) * colStep;

        for( const PLY& p : columns[i].plies )
        {
            const int y1 = yOf( p.z + p.m->thickness_nm );
            const int y2 = yOf( p.z );
            dc.SetPen( wxPen( dark ? wxColour( 40, 40, 40 ) : wxColour( 95, 95, 95 ), 1 ) );
            dc.SetBrush( wxBrush( plyColour( *p.m ) ) );
            dc.DrawRectangle( x, y1, colW, std::max( 2, y2 - y1 ) );
        }

        dc.SetClippingRegion( x, bottom + 1, colStep - 4, size.y - bottom - 3 );
        dc.SetTextForeground( fg );
        dc.DrawText( columns[i].title, x, bottom + 3 );
        dc.SetTextForeground( subFg );
        int lineY = bottom + 3 + dc.GetCharHeight();

        for( const wxString& captionLine : wxSplit( columns[i].subtitle, '\n', '\0' ) )
        {
            dc.DrawText( captionLine, x, lineY );
            lineY += dc.GetCharHeight();
        }

        dc.DestroyClippingRegion();
    }

    // Copper layer names at the right of the last column, aligned to their Z.
    std::set<int> named;
    const int     labelX = left + static_cast<int>( columns.size() ) * colStep - 8;
    dc.SetTextForeground( copperInk );

    for( const COLUMN& c : columns )
    {
        for( const PLY& p : c.plies )
        {
            if( p.cu >= 0 && named.insert( p.cu ).second && m_board )
            {
                dc.DrawText( m_board->GetLayerName( static_cast<PCB_LAYER_ID>( p.cu ) ), labelX,
                             yOf( p.z ) - dc.GetCharHeight() / 2 - 1 );
            }
        }
    }
}


bool PANEL_SETUP_RIGID_FLEX::validateStructure( wxString* aError, WX_GRID** aErrorGrid,
                                                int* aErrorRow, int* aErrorCol ) const
{
    auto fail = [&]( const wxString& aMsg, WX_GRID* aGrid = nullptr, int aRow = -1, int aCol = -1 )
    {
        if( aError )
            *aError = aMsg;
        if( aErrorGrid )
            *aErrorGrid = aGrid;
        if( aErrorRow )
            *aErrorRow = aRow;
        if( aErrorCol )
            *aErrorCol = aCol;
        return false;
    };

    for( size_t i = 0; i < m_stagedStructure.regions.size(); ++i )
    {
        const auto& r = m_stagedStructure.regions[i];
        if( r.name.empty() || r.stack_id.empty() || r.shape.outline.size() < 3 )
            return fail( _( "Each region requires a name, regional stack, and valid outline." ),
                         m_regions, static_cast<int>( i ), r.name.empty() ? 0 : 2 );
    }

    for( size_t i = 0; i < m_stagedStructure.stacks.size(); ++i )
    {
        const auto& s = m_stagedStructure.stacks[i];
        if( s.name.empty() || BOARD_STRUCTURE::StackThicknessMm( s ) <= 0.0 )
            return fail( _( "Each regional stack requires a name and positive finished thickness." ),
                         m_stacks, static_cast<int>( i ), 0 );
    }

    for( size_t i = 0; i < m_stagedStructure.stiffeners.size(); ++i )
    {
        const auto& s = m_stagedStructure.stiffeners[i];
        if( s.material.empty() || s.thickness_nm <= 0 )
            return fail( _( "Each stiffener requires a material and positive thickness." ),
                         m_stiffeners, static_cast<int>( i ), s.material.empty() ? 2 : 4 );
    }

    for( size_t i = 0; i < m_stagedStructure.coverlays.size(); ++i )
    {
        const auto& c = m_stagedStructure.coverlays[i];
        if( c.material.empty() || c.thickness_nm <= 0 || c.registration_tolerance_nm < 0 )
            return fail( _( "Each coverlay requires a material, positive thickness, and nonnegative registration tolerance." ),
                         m_coverlays, static_cast<int>( i ), c.material.empty() ? 2 : 4 );
    }

    std::set<std::string> bendIds;
    for( size_t i = 0; i < m_stagedStructure.bends.size(); ++i )
    {
        const auto& b = m_stagedStructure.bends[i];
        if( b.id.empty() || !bendIds.insert( b.id ).second )
            return fail( _( "Each bend requires a unique non-empty name." ), m_bends,
                         static_cast<int>( i ), 0 );

        if( !std::isfinite( b.angle_degrees ) || std::abs( b.angle_degrees ) > 360.0
            || !std::isfinite( b.inner_radius_mm ) || b.inner_radius_mm <= 0.0 )
        {
            return fail( _( "Bend angle must be in [-360°, 360°] and inner radius must be positive." ),
                         m_bends, static_cast<int>( i ), 2 );
        }
    }

    if( !m_stagedStructure.Empty() )
    {
        const BOARD_STRUCTURE_VALIDATION structural = m_stagedStructure.Validate();

        if( !structural.IsValid() )
        {
            wxString msg;
            for( const std::string& item : structural.errors )
            {
                if( !msg.empty() )
                    msg += wxS( "; " );
                msg += wxString::FromUTF8( item );
            }

            return fail( msg, currentGrid(), -1, -1 );
        }
    }

    if( aError )
        aError->clear();

    return true;
}


bool PANEL_SETUP_RIGID_FLEX::Validate( wxString* aError ) const
{
    return validateStructure( aError );
}


bool PANEL_SETUP_RIGID_FLEX::TransferDataFromWindow()
{
    for( WX_GRID* grid : { m_regions, m_stacks, m_stiffeners, m_coverlays, m_bends } )
        grid->CommitPendingChanges();

    wxString error;
    WX_GRID* errorGrid = nullptr;
    int      errorRow  = -1;
    int      errorCol  = -1;

    if( !validateStructure( &error, &errorGrid, &errorRow, &errorCol ) )
    {
        markChanged();

        if( errorGrid )
        {
            if( errorGrid == m_regions )
                m_book->SetSelection( PAGE_REGIONS );
            else if( errorGrid == m_stacks )
                m_book->SetSelection( PAGE_STACKS );
            else if( errorGrid == m_stiffeners )
                m_book->SetSelection( PAGE_STIFFENERS );
            else if( errorGrid == m_coverlays )
                m_book->SetSelection( PAGE_COVERLAYS );
            else if( errorGrid == m_bends )
                m_book->SetSelection( PAGE_BENDS );
        }

        if( PAGED_DIALOG* dlg = PAGED_DIALOG::GetDialog( this ) )
            dlg->SetError( error, this, errorGrid, errorRow, errorCol );

        return false;
    }

    return true;
}


bool PANEL_SETUP_RIGID_FLEX::ApplyChanges()
{
    if( !TransferDataFromWindow() )
        return false;

    if( !m_board )
        return true;

    if( m_board->GetBoardStructure().ToJson() != m_stagedStructure.ToJson() )
    {
        if( m_frame )
            m_frame->CommitBoardStructure( m_stagedStructure, _( "Edit board structure" ) );
        else
            m_board->GetBoardStructure() = m_stagedStructure;
    }

    return true;
}


void PANEL_SETUP_RIGID_FLEX::LoadRecords( const std::vector<RIGID_FLEX_UI_RECORD>& aRegions,
                                          const std::vector<RIGID_FLEX_UI_RECORD>& aStacks,
                                          const std::vector<RIGID_FLEX_UI_RECORD>& aStiffeners,
                                          const std::vector<RIGID_FLEX_UI_RECORD>& aCoverlays,
                                          const std::vector<RIGID_FLEX_UI_RECORD>& aBends )
{
    m_regionData    = aRegions;
    m_stackData     = aStacks;
    m_stiffenerData = aStiffeners;
    m_coverlayData  = aCoverlays;
    m_bendData      = aBends;
    syncGridsFromStructure();
}


void PANEL_SETUP_RIGID_FLEX::GetRecords( std::vector<RIGID_FLEX_UI_RECORD>& aRegions,
                                         std::vector<RIGID_FLEX_UI_RECORD>& aStacks,
                                         std::vector<RIGID_FLEX_UI_RECORD>& aStiffeners,
                                         std::vector<RIGID_FLEX_UI_RECORD>& aCoverlays,
                                         std::vector<RIGID_FLEX_UI_RECORD>& aBends ) const
{
    aRegions    = m_regionData;
    aStacks     = m_stackData;
    aStiffeners = m_stiffenerData;
    aCoverlays  = m_coverlayData;
    aBends      = m_bendData;
}
