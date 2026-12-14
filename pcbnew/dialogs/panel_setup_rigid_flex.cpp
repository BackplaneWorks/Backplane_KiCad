#include "panel_setup_rigid_flex.h"
#include "dialog_structure_stack_preset.h"

#include <pcb_edit_frame.h>
#include <board.h>
#include <board_structure.h>
#include <layer_ids.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <algorithm>
#include <set>
#include <wx/button.h>
#include <wx/choicdlg.h>
#include <wx/dialog.h>
#include <wx/display.h>
#include <wx/grid.h>
#include <wx/notebook.h>
#include <wx/dcbuffer.h>
#include <wx/panel.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/msgdlg.h>
#include <wx/tokenzr.h>
#include <math/util.h>

namespace
{
enum
{
    ID_RF_ADD = wxID_HIGHEST + 141,
    ID_RF_DELETE
    , ID_RF_LAYERS
};

/// Colour used for a ply in the cross-section views (category + material).
wxColour plyColour( const BOARD_STRUCTURE_MATERIAL& aMaterial )
{
    const wxString category = wxString::FromUTF8( aMaterial.category ).Lower();
    const wxString material = wxString::FromUTF8( aMaterial.material ).Lower();
    if( category == wxS( "copper" ) ) return wxColour( 200, 117, 51 );
    if( category.Contains( wxS( "coverlay" ) ) ) return wxColour( 214, 160, 20 );
    if( category.Contains( wxS( "stiffener" ) ) ) return wxColour( 150, 155, 160 );
    if( category.Contains( wxS( "adhesive" ) ) || category == wxS( "psa" ) ) return wxColour( 240, 228, 160 );
    if( category.Contains( wxS( "emi" ) ) ) return wxColour( 190, 195, 205 );
    if( material.Contains( wxS( "polyimide" ) ) || material.Contains( wxS( "kapton" ) ) || material.Contains( wxS( "pyralux" ) ) )
        return wxColour( 230, 170, 40 );
    return wxColour( 120, 150, 95 ); // FR4 / prepreg
}

/// Clamp an initial dialog size so it stays within the active display's work area.
wxSize clampedDialogSize( wxWindow* aParent, wxSize aDesired )
{
    int idx = aParent ? wxDisplay::GetFromWindow( aParent ) : wxNOT_FOUND;
    if( idx == wxNOT_FOUND )
        idx = 0;

    if( wxDisplay::GetCount() > 0 )
    {
        const wxRect work = wxDisplay( idx ).GetClientArea();
        if( work.GetWidth() > 0 && work.GetHeight() > 0 )
        {
            const int maxW = std::max( 640, ( work.GetWidth() * 92 ) / 100 );
            const int maxH = std::max( 480, ( work.GetHeight() * 92 ) / 100 );
            aDesired.SetWidth( std::min( aDesired.GetWidth(), maxW ) );
            aDesired.SetHeight( std::min( aDesired.GetHeight(), maxH ) );
        }
    }

    return aDesired;
}

/**
 * Editor for one regional sub-stack: ordered plies with category, material,
 * copper layer (by board layer name), thickness with tolerances, Dk/Df and
 * physical Z offset, plus a live, to-scale cross-section.
 */
class STACK_LAYERS_DIALOG : public wxDialog
{
    enum COL { C_ID, C_CATEGORY, C_MATERIAL, C_LAYER, C_THK, C_MIN, C_MAX, C_DK, C_DF, C_Z, C_COUNT };

public:
    STACK_LAYERS_DIALOG( wxWindow* parent, const BOARD* aBoard, BOARD_STRUCTURE_STACK& stack ) :
            wxDialog( parent, wxID_ANY, wxString::Format( _( "Sub-Stack Layers: %s" ), wxString::FromUTF8( stack.name ) ),
                      wxDefaultPosition, clampedDialogSize( parent, wxSize( 1480, 640 ) ),
                      wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER ),
            m_board( aBoard ), m_stack( stack ), m_working( stack )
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
        root->Add( new wxStaticText( this, wxID_ANY,
                                     _( "Plies are listed top to bottom. Copper plies reference the board copper layer "
                                        "they carry; shared layers must keep the same Z offset in every sub-stack." ) ),
                   0, wxALL, 6 );
        m_grid = new wxGrid( this, wxID_ANY );
        m_grid->CreateGrid( 0, C_COUNT );
        const wxString labels[] = { _( "ID" ), _( "Category" ), _( "Material" ), _( "Copper layer" ),
                                    _( "Thickness (mm)" ), _( "Min (mm)" ), _( "Max (mm)" ), _( "Dk" ), _( "Df" ),
                                    _( "Z bottom (mm)" ) };
        const int widths[] = { 90, 100, 245, 115, 120, 85, 85, 60, 70, 115 };
        m_grid->SetRowLabelSize( 34 );
        for( int i = 0; i < C_COUNT; ++i )
        {
            m_grid->SetColLabelValue( i, labels[i] );
            m_grid->SetColSize( i, widths[i] );
        }
        wxArrayString categories;
        for( const char* c : { "copper", "dielectric", "prepreg", "adhesive", "coverlay", "stiffener", "psa", "emi_shield" } )
            categories.Add( c );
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
        m_grid->Bind( wxEVT_GRID_CELL_CHANGED, [this]( wxGridEvent& e ) { RefreshSummary(); e.Skip(); } );

        auto* body = new wxBoxSizer( wxHORIZONTAL );
        body->Add( m_grid, 1, wxEXPAND | wxRIGHT, 6 );
        m_section = new wxPanel( this, wxID_ANY, wxDefaultPosition, wxSize( 260, -1 ) );
        m_section->SetBackgroundStyle( wxBG_STYLE_PAINT );
        m_section->Bind( wxEVT_PAINT, &STACK_LAYERS_DIALOG::OnPaintSection, this );
        body->Add( m_section, 0, wxEXPAND );
        root->Add( body, 1, wxEXPAND | wxLEFT | wxRIGHT, 6 );

        m_summary = new wxStaticText( this, wxID_ANY, wxEmptyString );
        root->Add( m_summary, 0, wxEXPAND | wxALL, 6 );

        auto* row = new wxBoxSizer( wxHORIZONTAL );
        auto add = [&]( const wxString& label, int id )
        {
            auto* b = new wxButton( this, id, label );
            row->Add( b, 0, wxRIGHT, 4 );
            Bind( wxEVT_BUTTON, &STACK_LAYERS_DIALOG::OnButton, this, id );
        };
        add( _( "Add Ply" ), wxID_ADD );
        add( _( "Delete" ), wxID_REMOVE );
        add( _( "Move Up" ), wxID_UP );
        add( _( "Move Down" ), wxID_DOWN );
        add( _( "Restack Z" ), wxID_REFRESH );
        row->AddStretchSpacer();
        row->Add( new wxButton( this, wxID_CANCEL, _( "Cancel" ) ), 0, wxRIGHT, 4 );
        row->Add( new wxButton( this, wxID_OK, _( "OK" ) ), 0 );
        root->Add( row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6 );
        SetSizer( root );

        // Display top ply first (largest Z).
        std::vector<size_t> order( m_working.layers.size() );
        for( size_t i = 0; i < order.size(); ++i ) order[i] = i;
        std::stable_sort( order.begin(), order.end(),
                          [&]( size_t a, size_t b ) { return m_working.layers[a].z_offset_nm > m_working.layers[b].z_offset_nm; } );
        for( size_t i : order ) AddLayer( m_working.layers[i] );
        m_grid->AutoSizeColumns( false );
        for( int col = 0; col < C_COUNT; ++col )
            m_grid->SetColSize( col, std::max( m_grid->GetColSize( col ) + 14, widths[col] ) );
        RefreshSummary();
        CentreOnParent();
    }

private:
    wxString layerName( int aLayer ) const
    {
        for( size_t i = 0; i < m_layerIds.size(); ++i )
            if( m_layerIds[i] == aLayer ) return m_layerNames[i + 1];
        return wxS( "-" );
    }

    int layerId( const wxString& aName ) const
    {
        for( size_t i = 0; i < m_layerIds.size(); ++i )
            if( m_layerNames[i + 1] == aName ) return m_layerIds[i];
        return -1;
    }

    static wxString num( double v, int digits = 4 ) { return wxString::FromCDouble( v, digits ); }

    void AddLayer( const BOARD_STRUCTURE_STACK::LAYER_INSTANCE& layer )
    {
        m_grid->AppendRows();
        const int row = m_grid->GetNumberRows() - 1;
        const BOARD_STRUCTURE_MATERIAL* material = nullptr;
        for( const auto& candidate : m_working.materials )
            if( candidate.id == layer.material_id ) { material = &candidate; break; }
        m_grid->SetCellValue( row, C_ID, wxString::FromUTF8( layer.material_id ) );
        m_grid->SetCellValue( row, C_LAYER, layerName( layer.global_copper_layer ) );
        m_grid->SetCellValue( row, C_Z, num( layer.z_offset_nm / 1e6 ) );
        if( !material ) return;
        m_grid->SetCellValue( row, C_CATEGORY, wxString::FromUTF8( material->category ) );
        m_grid->SetCellValue( row, C_MATERIAL, wxString::FromUTF8( material->material ) );
        m_grid->SetCellValue( row, C_THK, num( material->thickness_nm / 1e6 ) );
        m_grid->SetCellValue( row, C_MIN, num( material->min_thickness_nm / 1e6 ) );
        m_grid->SetCellValue( row, C_MAX, num( material->max_thickness_nm / 1e6 ) );
        m_grid->SetCellValue( row, C_DK, material->dielectric_constant > 0 ? num( material->dielectric_constant, 2 ) : wxString() );
        m_grid->SetCellValue( row, C_DF, material->loss_tangent > 0 ? num( material->loss_tangent, 4 ) : wxString() );
    }

    void SwapRows( int a, int b )
    {
        for( int col = 0; col < C_COUNT; ++col )
        {
            wxString value = m_grid->GetCellValue( a, col );
            m_grid->SetCellValue( a, col, m_grid->GetCellValue( b, col ) );
            m_grid->SetCellValue( b, col, value );
        }
    }

    void OnButton( wxCommandEvent& event )
    {
        m_grid->SaveEditControlValue();
        const int row = m_grid->GetGridCursorRow();
        if( event.GetId() == wxID_ADD )
        {
            m_grid->AppendRows();
            const int r = m_grid->GetNumberRows() - 1;
            m_grid->SetCellValue( r, C_ID, wxString::Format( wxS( "%s-%d" ), wxString::FromUTF8( m_working.id ), r + 1 ) );
            m_grid->SetCellValue( r, C_CATEGORY, wxS( "dielectric" ) );
            m_grid->SetCellValue( r, C_MATERIAL, wxS( "Polyimide" ) );
            m_grid->SetCellValue( r, C_LAYER, wxS( "-" ) );
            for( int col : { C_THK, C_MIN, C_MAX } ) m_grid->SetCellValue( r, col, num( 0.025 ) );
            m_grid->SetCellValue( r, C_Z, num( 0.0 ) );
        }
        else if( event.GetId() == wxID_REFRESH )
        {
            Restack();
        }
        else if( row >= 0 && row < m_grid->GetNumberRows() )
        {
            if( event.GetId() == wxID_REMOVE ) m_grid->DeleteRows( row );
            else
            {
                const int other = event.GetId() == wxID_UP ? row - 1 : row + 1;
                if( other >= 0 && other < m_grid->GetNumberRows() )
                {
                    SwapRows( row, other );
                    m_grid->SetGridCursor( other, 0 );
                }
            }
        }
        RefreshSummary();
    }

    /// Recompute Z offsets from the row order, keeping the first dielectric
    /// core centred on Z = 0 (the common flex datum).
    void Restack()
    {
        const int rows = m_grid->GetNumberRows();
        std::vector<double> t( rows, 0.0 );
        double total = 0.0;
        int core = -1;
        for( int r = 0; r < rows; ++r )
        {
            m_grid->GetCellValue( r, C_THK ).ToCDouble( &t[r] );
            const wxString cat = m_grid->GetCellValue( r, C_CATEGORY ).Lower();
            if( core < 0 && cat == wxS( "dielectric" ) && m_grid->GetCellValue( r, C_MATERIAL ).Lower().Contains( wxS( "polyimide" ) ) )
                core = r;
            total += t[r];
        }
        double z = 0.0;
        if( core >= 0 )
        {
            for( int r = 0; r < core; ++r ) z += t[r];
            z += t[core] / 2.0;
        }
        else
        {
            z = total / 2.0;
        }
        for( int r = 0; r < rows; ++r )
        {
            z -= t[r];
            m_grid->SetCellValue( r, C_Z, num( z ) );
        }
    }

    void RefreshSummary()
    {
        double total = 0.0;
        int copper = 0;
        for( int r = 0; r < m_grid->GetNumberRows(); ++r )
        {
            double t = 0.0;
            m_grid->GetCellValue( r, C_THK ).ToCDouble( &t );
            total += t;
            copper += m_grid->GetCellValue( r, C_CATEGORY ).Lower() == wxS( "copper" );
        }
        m_summary->SetLabel( wxString::Format( _( "%s sub-stack: %d plies, %d copper layers, finished thickness %s mm" ),
                                               m_working.kind == BOARD_STRUCTURE_STACK_KIND::FLEX ? _( "Flex" ) : _( "Rigid" ),
                                               m_grid->GetNumberRows(), copper, num( total, 3 ) ) );
        m_section->Refresh();
    }

    void OnPaintSection( wxPaintEvent& )
    {
        wxAutoBufferedPaintDC dc( m_section );
        const wxSize size = m_section->GetClientSize();
        dc.SetBackground( wxBrush( m_section->GetBackgroundColour() ) );
        dc.Clear();
        const int rows = m_grid->GetNumberRows();
        if( rows == 0 ) return;
        std::vector<double> t( rows, 0.0 );
        double total = 0.0;
        for( int r = 0; r < rows; ++r )
        {
            m_grid->GetCellValue( r, C_THK ).ToCDouble( &t[r] );
            total += std::max( 0.0, t[r] );
        }
        // Each ply gets at least 14 px so thin copper and coverlay stay legible.
        const int minBand = 14;
        const int available = std::max( rows * minBand, size.y - 20 );
        const double scale = total > 0 ? ( available - rows * minBand ) / total : 0.0;
        int y = 10;
        dc.SetFont( wxFont( wxFontInfo( 8 ) ) );
        for( int r = 0; r < rows; ++r )
        {
            BOARD_STRUCTURE_MATERIAL m;
            m.category = m_grid->GetCellValue( r, C_CATEGORY ).ToUTF8().data();
            m.material = m_grid->GetCellValue( r, C_MATERIAL ).ToUTF8().data();
            const int h = minBand + KiROUND( std::max( 0.0, t[r] ) * scale );
            dc.SetPen( wxPen( wxColour( 80, 80, 80 ) ) );
            dc.SetBrush( wxBrush( plyColour( m ) ) );
            dc.DrawRectangle( 8, y, 90, h );
            wxString label = m_grid->GetCellValue( r, C_LAYER );
            if( label == wxS( "-" ) ) label = m_grid->GetCellValue( r, C_CATEGORY );
            dc.SetTextForeground( wxSystemSettings::GetColour( wxSYS_COLOUR_WINDOWTEXT ) );
            dc.DrawText( wxString::Format( wxS( "%s  %s mm" ), label, m_grid->GetCellValue( r, C_THK ) ), 104,
                         y + h / 2 - dc.GetCharHeight() / 2 );
            y += h;
        }
    }

    bool Transfer()
    {
        m_error.clear();
        m_grid->SaveEditControlValue();
        std::vector<BOARD_STRUCTURE_STACK::LAYER_INSTANCE> layers;
        std::vector<BOARD_STRUCTURE_MATERIAL> materials;
        std::set<int> copperLayerSet;
        std::vector<std::pair<int64_t, int>> copperByHeight;
        std::set<std::string> materialIds;
        for( int row = 0; row < m_grid->GetNumberRows(); ++row )
        {
            auto invalid = [&]( const wxString& message )
            {
                m_error = wxString::Format( _( "Row %d: %s" ), row + 1, message );
                return false;
            };
            const wxString id = m_grid->GetCellValue( row, C_ID ).Trim();
            const wxString category = m_grid->GetCellValue( row, C_CATEGORY ).Trim().Lower();
            if( id.empty() || category.empty() ) return invalid( _( "ID and category are required." ) );
            double thickness = 0, minThickness = 0, maxThickness = 0, z = 0, dk = 0, df = 0;
            const wxString dkText = m_grid->GetCellValue( row, C_DK ).Trim();
            const wxString dfText = m_grid->GetCellValue( row, C_DF ).Trim();
            if( !m_grid->GetCellValue( row, C_THK ).ToCDouble( &thickness )
                || !m_grid->GetCellValue( row, C_MIN ).ToCDouble( &minThickness )
                || !m_grid->GetCellValue( row, C_MAX ).ToCDouble( &maxThickness )
                || !m_grid->GetCellValue( row, C_Z ).ToCDouble( &z )
                || ( !dkText.empty() && !dkText.ToCDouble( &dk ) ) || ( !dfText.empty() && !dfText.ToCDouble( &df ) )
                || !std::isfinite( thickness ) || !std::isfinite( z ) || thickness <= 0 || minThickness < 0
                || maxThickness < minThickness
                || ( maxThickness > 0 && ( minThickness > thickness || thickness > maxThickness ) ) )
                return invalid( _( "thickness, tolerances, Dk/Df and Z must be numeric; min <= nominal <= max." ) );
            if( ( dk != 0 && dk < 1.0 ) || df < 0 || df >= 1.0 )
                return invalid( _( "Dk must be at least 1 and Df between 0 and 1." ) );
            const int copper = layerId( m_grid->GetCellValue( row, C_LAYER ) );
            if( ( category == wxS( "copper" ) ) != ( copper >= 0 ) )
                return invalid( _( "copper plies, and only copper plies, need a copper layer." ) );
            if( copper >= 0 && !copperLayerSet.insert( copper ).second ) return invalid( _( "copper layer is used twice." ) );
            BOARD_STRUCTURE_MATERIAL material;
            material.id = id.ToUTF8().data();
            if( !materialIds.insert( material.id ).second ) return invalid( _( "ID is duplicated." ) );
            material.category = category.ToUTF8().data();
            material.material = m_grid->GetCellValue( row, C_MATERIAL ).Trim().ToUTF8().data();
            if( material.material.empty() ) material.material = material.category;
            material.thickness_nm = static_cast<int64_t>( std::llround( thickness * 1e6 ) );
            material.min_thickness_nm = static_cast<int64_t>( std::llround( minThickness * 1e6 ) );
            material.max_thickness_nm = static_cast<int64_t>( std::llround( maxThickness * 1e6 ) );
            material.dielectric_constant = dk;
            material.loss_tangent = df;
            materials.push_back( material );
            layers.push_back( { material.id, copper, static_cast<int64_t>( std::llround( z * 1e6 ) ) } );
            if( copper >= 0 ) copperByHeight.emplace_back( static_cast<int64_t>( std::llround( z * 1e6 ) ), copper );
        }
        m_working.materials = std::move( materials );
        m_working.layers = std::move( layers );
        std::stable_sort( copperByHeight.begin(), copperByHeight.end(),
                          []( const auto& a, const auto& b ) { return a.first > b.first; } );
        m_working.copper_layers.clear();
        for( const auto& copper : copperByHeight ) m_working.copper_layers.push_back( copper.second );
        m_stack = std::move( m_working );
        return true;
    }

    void EndModal( int retCode ) override
    {
        if( retCode == wxID_OK && !Transfer() )
        {
            wxMessageBox( m_error, _( "Invalid sub-stack ply" ), wxOK | wxICON_ERROR, this );
            return;
        }
        wxDialog::EndModal( retCode );
    }

    const BOARD*              m_board;
    BOARD_STRUCTURE_STACK&    m_stack;
    BOARD_STRUCTURE_STACK     m_working;
    wxGrid*                   m_grid;
    wxPanel*                  m_section;
    wxStaticText*             m_summary;
    wxArrayString             m_layerNames;
    std::vector<PCB_LAYER_ID> m_layerIds;
    wxString                  m_error;
};

wxString polygonText( const BOARD_STRUCTURE_POLYGON& polygon )
{
    wxString result;
    for( const VECTOR2I& point : polygon.outline )
    {
        if( !result.empty() ) result += "; ";
        result += wxString::Format( "%.4f,%.4f", point.x / 1e6, point.y / 1e6 );
    }
    return result;
}

/// Compact, human readable outline summary for the record grids.
wxString polygonSummary( const BOARD_STRUCTURE_POLYGON& polygon, bool aWithPosition = true )
{
    if( polygon.outline.empty() )
        return wxEmptyString;
    BOX2I box( polygon.outline.front(), VECTOR2I( 0, 0 ) );
    for( const VECTOR2I& p : polygon.outline )
        box.Merge( p );
    wxString text = wxString::Format( _( "%zu vertices, %.2f x %.2f mm" ), polygon.outline.size(),
                                      box.GetWidth() / 1e6, box.GetHeight() / 1e6 );
    if( aWithPosition )
        text += wxString::Format( _( " at (%.2f, %.2f)" ), box.GetX() / 1e6, box.GetY() / 1e6 );
    if( !polygon.holes.empty() )
        text += wxString::Format( _( ", %zu holes" ), polygon.holes.size() );
    return text;
}

bool parsePolygon( const wxString& text, BOARD_STRUCTURE_POLYGON& polygon )
{
    wxStringTokenizer tokenizer( text, ";" );
    bool malformed = false;
    while( tokenizer.HasMoreTokens() )
    {
        wxString token = tokenizer.GetNextToken();
        double x = 0.0, y = 0.0;
        char extra = 0;
        if( sscanf( token.ToUTF8().data(), " %lf , %lf %c", &x, &y, &extra ) == 2 && std::isfinite( x ) && std::isfinite( y ) )
            polygon.outline.emplace_back( KiROUND( x * 1e6 ), KiROUND( y * 1e6 ) );
        else malformed = true;
    }
    return !malformed && polygon.outline.size() >= 3;
}

bool strictDouble( const wxString& text, double& value )
{
    wxString s = text; s.Trim( true ).Trim( false ); return !s.empty() && s.ToDouble( &value ) && std::isfinite( value );
}
wxString afterWord( const wxString& text, const wxString& word )
{
    const int pos = text.Find( word ); return pos == wxNOT_FOUND ? wxString() : text.Mid( pos + word.Length() ).Trim( false );
}
}

PANEL_SETUP_RIGID_FLEX::PANEL_SETUP_RIGID_FLEX( wxWindow* aParent, PCB_EDIT_FRAME* aFrame ) :
        wxPanel( aParent ), m_frame( aFrame ), m_book( new wxNotebook( this, wxID_ANY ) ),
        m_regions( nullptr ), m_stacks( nullptr ), m_stiffeners( nullptr ),
        m_coverlays( nullptr ), m_bends( nullptr ), m_validation( nullptr ), m_preview( nullptr )
        , m_board( aFrame ? aFrame->GetBoard() : nullptr )
{
    wxBoxSizer* root = new wxBoxSizer( wxVERTICAL );
    root->Add( new wxStaticText( this, wxID_ANY,
                                 _( "Define physical regions, local stackups, reinforcement, coverlay, and bends. "
                                    "Electrical artwork remains in the flat board coordinates." ) ),
               0, wxALL | wxEXPAND, 6 );
    m_preview = new wxPanel( this, wxID_ANY, wxDefaultPosition, wxSize( -1, 280 ) );
    m_preview->SetBackgroundStyle( wxBG_STYLE_PAINT );
    m_preview->Bind( wxEVT_PAINT, &PANEL_SETUP_RIGID_FLEX::OnPreviewPaint, this );
    root->Add( m_preview, 0, wxALL | wxEXPAND, 6 );

    BuildRecordPage( m_book, _( "Regions" ), m_regions,
                     { _( "Name" ), _( "Type (derived)" ), _( "Regional stack" ), _( "Outline (mm)" ), _( "ID (read-only)" ) } );
    BuildRecordPage( m_book, _( "Regional stackup" ), m_stacks,
                     { _( "Name" ), _( "Kind" ), _( "Copper layers" ), _( "Construction" ), _( "Total (mm)" ), _( "Continuity" ) } );
    BuildRecordPage( m_book, _( "Stiffeners" ), m_stiffeners,
                     { _( "ID (read-only)" ), _( "Side" ), _( "Material" ), _( "Outline / region" ), _( "Adhesive, tolerance" ) } );
    BuildRecordPage( m_book, _( "Coverlay" ), m_coverlays,
                     { _( "ID (read-only)" ), _( "Side" ), _( "Material" ), _( "Coverage / openings" ), _( "Adhesive, thickness, registration" ) } );
    BuildRecordPage( m_book, _( "Bends" ), m_bends,
                     { _( "Name" ), _( "Region" ), _( "Angle" ), _( "Inner radius" ), _( "Fold order" ),
                       _( "Axis start -> end (mm)" ), _( "Moving side" ), _( "Neutral axis (mm)" ) } );
    root->Add( m_book, 1, wxEXPAND | wxLEFT | wxRIGHT, 6 );

    wxBoxSizer* buttons = new wxBoxSizer( wxHORIZONTAL );
    buttons->Add( new wxButton( this, ID_RF_ADD, _( "Add" ) ), 0, wxRIGHT, 4 );
    buttons->Add( new wxButton( this, ID_RF_DELETE, _( "Delete" ) ), 0, wxRIGHT, 12 );
    buttons->Add( new wxButton( this, ID_RF_LAYERS, _( "Edit stack layers…" ) ), 0, wxRIGHT, 12 );
    buttons->Add( new wxStaticText( this, wxID_ANY, _( "Validation:" ) ), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4 );
    m_validation = new wxTextCtrl( this, wxID_ANY, _( "No structural errors" ), wxDefaultPosition,
                                   wxDefaultSize, wxTE_READONLY );
    buttons->Add( m_validation, 1, wxEXPAND );
    root->Add( buttons, 0, wxALL | wxEXPAND, 6 );
    SetSizerAndFit( root );

    if( m_board )
    {
        m_stagedStructure = m_board->GetBoardStructure();
        std::vector<RIGID_FLEX_UI_RECORD> regions, stacks, stiffeners, coverlays, bends;
        const BOARD_STRUCTURE& structure = m_board->GetBoardStructure();
        for( const auto& s : structure.stacks )
        {
            wxString materials;
            wxString copperLayers;
            for( int layer : s.copper_layers )
            {
                if( !copperLayers.empty() ) copperLayers += ",";
                copperLayers += m_board->GetLayerName( static_cast<PCB_LAYER_ID>( layer ) );
            }
            materials = wxString::Format( "%zu layers", s.layers.size() );
            double thickness = 0;
            for( const auto& material : s.materials ) thickness += material.thickness_nm / 1e6;
            stacks.push_back( { wxString::FromUTF8( s.name ),
                                s.kind == BOARD_STRUCTURE_STACK_KIND::FLEX ? _( "Flex" ) : _( "Rigid" ),
                                copperLayers, materials,
                                wxString::Format( "%.4f", thickness ),
                                wxString::FromUTF8( s.continuity_id ) } );
        }
        for( const auto& r : structure.regions )
        {
            const BOARD_STRUCTURE_STACK* stack = structure.StackForRegion( r );
            regions.push_back( { wxString::FromUTF8( r.name ),
                                 stack ? ( stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX ? _( "Flex" ) : _( "Rigid" ) ) : _( "Unknown" ),
                                 wxString::FromUTF8( r.stack_id ), polygonText( r.shape ),
                                 wxString::FromUTF8( r.id ), wxEmptyString } );
        }
        for( const auto& s : structure.stiffeners )
            stiffeners.push_back( { wxString::FromUTF8( s.id ), s.top ? _( "Top" ) : _( "Bottom" ),
                                    wxString::FromUTF8( s.material ), wxString::Format( "%s | %s", wxString::FromUTF8( s.region_id ), polygonText( s.shape ) ),
                                    wxString::Format( "%s; %.3f mm [%.3f..%.3f]", wxString::FromUTF8( s.adhesive ),
                                                      s.thickness_nm / 1e6, s.min_thickness_nm / 1e6,
                                                      s.max_thickness_nm / 1e6 ) + wxString::Format( "; adhesive %.3f mm", s.adhesive_thickness_nm / 1e6 ), wxEmptyString } );
        for( const auto& c : structure.coverlays )
            coverlays.push_back( { wxString::FromUTF8( c.region_id ), c.top ? _( "Top" ) : _( "Bottom" ),
                                   wxString::FromUTF8( c.material ), wxString::Format( "%s | %s", wxString::FromUTF8( c.region_id ), polygonText( c.coverage ) ),
                                   wxString::Format( "%s; thickness %.3f mm; adhesive %.3f mm; registration %.3f mm", wxString::FromUTF8( c.adhesive ), c.thickness_nm / 1e6, c.adhesive_thickness_nm / 1e6, c.registration_tolerance_nm / 1e6 ), wxEmptyString } );
        for( const auto& b : structure.bends )
            bends.push_back( { wxString::FromUTF8( b.id ), wxString::FromUTF8( b.region_id ),
                               wxString::Format( "%.3f deg", b.angle_degrees ), wxString::Format( "%.3f mm", b.inner_radius_mm ),
                               wxString::Format( "sequence %d; axis %.4f,%.4f -> %.4f,%.4f; side %s; neutral %.4f", b.sequence,
                                                 b.start.x / 1e6, b.start.y / 1e6, b.end.x / 1e6, b.end.y / 1e6,
                                                 b.moving_side_left ? "left" : "right", b.neutral_axis_offset_mm ), wxEmptyString } );
        LoadRecords( regions, stacks, stiffeners, coverlays, bends );
    }

    Bind( wxEVT_BUTTON, &PANEL_SETUP_RIGID_FLEX::OnAdd, this, ID_RF_ADD );
    Bind( wxEVT_BUTTON, &PANEL_SETUP_RIGID_FLEX::OnDelete, this, ID_RF_DELETE );
    Bind( wxEVT_BUTTON, [this]( wxCommandEvent& ) { EditSelectedStackLayers(); }, ID_RF_LAYERS );
}

void PANEL_SETUP_RIGID_FLEX::EditSelectedStackLayers()
{
    if( m_book->GetSelection() != 1 ) return;
    const int row = m_stacks->GetGridCursorRow();
    if( row < 0 || row >= (int) m_stagedStructure.stacks.size()
        || row >= (int) m_stackData.size() ) return;
    STACK_LAYERS_DIALOG dialog( this, m_frame ? m_frame->GetBoard() : nullptr, m_stagedStructure.stacks[row] );
    if( dialog.ShowModal() == wxID_OK )
    {
        wxString copper;
        for( const auto& layer : m_stagedStructure.stacks[row].copper_layers )
        {
            if( !copper.empty() ) copper += ",";
            copper += m_frame->GetBoard()->GetLayerName( static_cast<PCB_LAYER_ID>( layer ) );
        }
        m_stackData[row].stack = copper;
        if( !m_stagedStructure.stacks[row].materials.empty() )
        {
            double thickness = 0;
            for( const auto& material : m_stagedStructure.stacks[row].materials )
                thickness += material.thickness_nm / 1e6;
            m_stackData[row].geometry = wxString::Format( "%zu layers", m_stagedStructure.stacks[row].layers.size() );
            m_stackData[row].details = wxString::Format( "%.4f", thickness );
        }
        m_stacks->SetCellValue( row, 2, copper );
        m_stacks->SetCellValue( row, 3, m_stackData[row].geometry );
        m_stacks->SetCellValue( row, 4, m_stackData[row].details );
        MarkChanged();
    }
}

void PANEL_SETUP_RIGID_FLEX::BuildRecordPage( wxNotebook* aBook, const wxString& aTitle,
                                               wxGrid*& aGrid, const wxArrayString& aColumns )
{
    wxPanel* page = new wxPanel( aBook );
    wxBoxSizer* sizer = new wxBoxSizer( wxVERTICAL );
    aGrid = new wxGrid( page, wxID_ANY );
    aGrid->CreateGrid( 0, aColumns.size() );
    aGrid->SetRowLabelSize( 32 );
    const int widths[] =
    {
        170, 170, 170, 170, 170, 170
    };

    if( aTitle == _( "Regions" ) )
    {
        const int regionWidths[] = { 170, 125, 150, 430, 180 };
        for( unsigned i = 0; i < aColumns.size(); ++i )
            aGrid->SetColSize( i, regionWidths[i] );
    }
    else if( aTitle == _( "Regional stackup" ) )
    {
        const int stackWidths[] = { 170, 100, 260, 140, 120, 180 };
        for( unsigned i = 0; i < aColumns.size(); ++i )
            aGrid->SetColSize( i, stackWidths[i] );
    }
    else if( aTitle == _( "Stiffeners" ) || aTitle == _( "Coverlay" ) )
    {
        const int overlayWidths[] = { 170, 100, 140, 360, 350 };
        for( unsigned i = 0; i < aColumns.size(); ++i )
            aGrid->SetColSize( i, overlayWidths[i] );
    }
    else if( aTitle == _( "Bends" ) )
    {
        const int bendWidths[] = { 110, 150, 110, 120, 100, 300, 120, 150 };
        for( unsigned i = 0; i < aColumns.size(); ++i )
            aGrid->SetColSize( i, bendWidths[i] );
    }
    else
    {
        for( unsigned i = 0; i < aColumns.size(); ++i )
            aGrid->SetColSize( i, widths[i] );
    }
    for( unsigned i = 0; i < aColumns.size(); ++i )
        aGrid->SetColLabelValue( i, aColumns[i] );
    aGrid->Bind( wxEVT_GRID_CELL_CHANGED, &PANEL_SETUP_RIGID_FLEX::OnCellChanged, this );
    sizer->Add( aGrid, 1, wxEXPAND | wxALL, 2 );
    page->SetSizer( sizer );
    aBook->AddPage( page, aTitle );
}

wxGrid* PANEL_SETUP_RIGID_FLEX::CurrentGrid() const { return m_book->GetSelection() == 0 ? m_regions :
    m_book->GetSelection() == 1 ? m_stacks : m_book->GetSelection() == 2 ? m_stiffeners :
    m_book->GetSelection() == 3 ? m_coverlays : m_bends; }

std::vector<RIGID_FLEX_UI_RECORD>& PANEL_SETUP_RIGID_FLEX::CurrentRecords()
{
    return m_book->GetSelection() == 0 ? m_regionData : m_book->GetSelection() == 1 ? m_stackData :
           m_book->GetSelection() == 2 ? m_stiffenerData : m_book->GetSelection() == 3 ? m_coverlayData : m_bendData;
}
const std::vector<RIGID_FLEX_UI_RECORD>& PANEL_SETUP_RIGID_FLEX::CurrentRecords() const
{ return const_cast<PANEL_SETUP_RIGID_FLEX*>( this )->CurrentRecords(); }

void PANEL_SETUP_RIGID_FLEX::OnAdd( wxCommandEvent& )
{
    wxGrid* grid = CurrentGrid();
    auto& records = CurrentRecords();

    // Regional stacks must always be physical stacks.  Use the starter-stack
    // chooser so a new row cannot enter the staged model with missing copper
    // mappings or layer instances.
    if( m_book->GetSelection() == 1 )
    {
        const wxString choices[] = { _( "Rigid" ), _( "Flex" ) };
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

        const BOARD_STRUCTURE_STACK* chosen = nullptr;
        for( const auto& stack : m_stagedStructure.stacks )
            if( stack.id == stackId )
            {
                chosen = &stack;
                break;
            }
        if( !chosen )
            return;

        RIGID_FLEX_UI_RECORD record;
        record.name = wxString::FromUTF8( chosen->name );
        record.type = chosen->kind == BOARD_STRUCTURE_STACK_KIND::FLEX ? _( "Flex" ) : _( "Rigid" );
        for( int layer : chosen->copper_layers )
        {
            if( !record.stack.empty() )
                record.stack += ",";
            record.stack += m_frame->GetBoard()->GetLayerName( static_cast<PCB_LAYER_ID>( layer ) );
        }
        for( const auto& material : chosen->materials )
        {
            if( !record.geometry.empty() )
                record.geometry += "; ";
            record.geometry += wxString::FromUTF8( material.material );
        }
        double totalMm = 0.0;
        for( const auto& material : chosen->materials )
            totalMm += material.thickness_nm / 1e6;
        record.details = wxString::Format( "%.4f", totalMm );
        record.extra = wxString::FromUTF8( chosen->continuity_id );
        records.push_back( record );
        grid->AppendRows();
        const int newRow = grid->GetNumberRows() - 1;
        const wxString* values[] = { &records.back().name, &records.back().type, &records.back().stack,
                                     &records.back().geometry, &records.back().details, &records.back().extra };
        for( int col = 0; col < grid->GetNumberCols() && col < 6; ++col )
            grid->SetCellValue( newRow, col, *values[col] );
        MarkChanged();
        return;
    }

    records.push_back( { wxString::Format( _( "Unnamed %zu" ), records.size() + 1 ), wxEmptyString,
                         wxEmptyString, wxEmptyString, wxEmptyString, wxEmptyString } );
    const std::string id = wxString::Format( "rf-%d-%zu", m_book->GetSelection(), records.size() ).ToUTF8().data();
    if( m_book->GetSelection() == 0 )
    {
        BOARD_STRUCTURE_REGION r; r.id = id; r.name = records.back().name.ToUTF8().data();
        r.shape.outline = { VECTOR2I( 0, 0 ), VECTOR2I( 1000000, 0 ), VECTOR2I( 1000000, 1000000 ) };
        m_stagedStructure.regions.push_back( r );
        records.back().type = _( "Rigid" );
        records.back().geometry = polygonText( r.shape );
        records.back().details = wxString::FromUTF8( id );
    }
    else if( m_book->GetSelection() == 2 )
    {
        BOARD_STRUCTURE_STIFFENER s; s.id = id; s.material = "FR4"; s.adhesive = "Acrylic";
        s.thickness_nm = 100000; s.min_thickness_nm = 100000; s.max_thickness_nm = 100000;
        s.shape.outline = { VECTOR2I( 0, 0 ), VECTOR2I( 100000, 0 ), VECTOR2I( 100000, 100000 ) };
        if( !m_stagedStructure.regions.empty() )
        {
            s.region_id = m_stagedStructure.regions.front().id;
            s.shape = m_stagedStructure.regions.front().shape;
        }
        m_stagedStructure.stiffeners.push_back( s );
        records.back().type = _( "Top" );
        records.back().stack = _( "FR4" );
        records.back().geometry = wxString::FromUTF8( s.region_id ) + " | " + polygonText( s.shape );
        records.back().details = _( "Acrylic; 0.100 mm [0.100..0.100]; adhesive 0.000 mm" );
    }
    else if( m_book->GetSelection() == 3 )
    {
        BOARD_STRUCTURE_COVERLAY c; c.id = id; c.material = "Polyimide"; c.thickness_nm = 25000;
        c.coverage.outline = { VECTOR2I( 0, 0 ), VECTOR2I( 100000, 0 ), VECTOR2I( 100000, 100000 ) };
        if( !m_stagedStructure.regions.empty() ) c.region_id = m_stagedStructure.regions.front().id;
        c.adhesive = "Acrylic"; c.adhesive_thickness_nm = 25000; c.registration_tolerance_nm = 75000;
        m_stagedStructure.coverlays.push_back( c );
        records.back().type = _( "Top" );
        records.back().stack = _( "Polyimide" );
        records.back().geometry = wxString::FromUTF8( c.region_id ) + " | " + polygonText( c.coverage );
        records.back().details = _( "Acrylic; thickness 0.025 mm; adhesive 0.025 mm; registration 0.075 mm" );
    }
    else
    {
        BOARD_STRUCTURE_BEND b; b.id = id; b.start = VECTOR2I( 0, 0 ); b.end = VECTOR2I( 1000000, 0 );
        b.inner_radius_mm = 1.0;
        for( const auto& region : m_stagedStructure.regions )
            if( const auto* stack = m_stagedStructure.StackForRegion( region ); stack
                && stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX )
            { b.region_id = region.id; break; }
        m_stagedStructure.bends.push_back( b );
        records.back().type = wxString::FromUTF8( b.region_id );
        records.back().stack = _( "90.000 deg" );
        records.back().geometry = _( "1.000 mm" );
        records.back().details = _( "sequence 0; axis 0.0000,0.0000 -> 1.0000,0.0000; side left; neutral -1.0000" );
    }
    grid->AppendRows();
    const int newRow = grid->GetNumberRows() - 1;
    const wxString* values[] = { &records.back().name, &records.back().type, &records.back().stack,
                                 &records.back().geometry, &records.back().details, &records.back().extra };
    for( int col = 0; col < grid->GetNumberCols() && col < 6; ++col )
        grid->SetCellValue( newRow, col, *values[col] );
    if( m_book->GetSelection() == 0 )
    {
        grid->SetReadOnly( newRow, 1 );
        grid->SetReadOnly( newRow, 4 );
    }
    else if( m_book->GetSelection() == 2 )
    {
        // Stiffeners use their generated ID as the stable model key; there is
        // no separate name field to persist in BOARD_STRUCTURE_STIFFENER.
        grid->SetReadOnly( newRow, 0 );
    }
    else if( m_book->GetSelection() == 4 && grid->GetNumberCols() >= 8 )
    {
        grid->SetCellValue( newRow, 4, wxS( "0" ) );
        grid->SetCellValue( newRow, 5, wxS( "0.0000,0.0000 -> 1.0000,0.0000" ) );
        grid->SetCellValue( newRow, 6, wxS( "left" ) );
        grid->SetCellValue( newRow, 7, _( "auto (t/2)" ) );
    }
    MarkChanged();
}

void PANEL_SETUP_RIGID_FLEX::OnDelete( wxCommandEvent& )
{
    wxGrid* grid = CurrentGrid();
    int row = grid->GetGridCursorRow();
    if( row < 0 || row >= (int) CurrentRecords().size() ) return;
    if( m_book->GetSelection() == 0 && row < (int) m_stagedStructure.regions.size() )
        m_stagedStructure.regions.erase( m_stagedStructure.regions.begin() + row );
    else if( m_book->GetSelection() == 1 && row < (int) m_stagedStructure.stacks.size() )
        m_stagedStructure.stacks.erase( m_stagedStructure.stacks.begin() + row );
    else if( m_book->GetSelection() == 2 && row < (int) m_stagedStructure.stiffeners.size() )
        m_stagedStructure.stiffeners.erase( m_stagedStructure.stiffeners.begin() + row );
    else if( m_book->GetSelection() == 3 && row < (int) m_stagedStructure.coverlays.size() )
        m_stagedStructure.coverlays.erase( m_stagedStructure.coverlays.begin() + row );
    else if( row < (int) m_stagedStructure.bends.size() )
        m_stagedStructure.bends.erase( m_stagedStructure.bends.begin() + row );
    CurrentRecords().erase( CurrentRecords().begin() + row );
    grid->DeleteRows( row );
    MarkChanged();
}

void PANEL_SETUP_RIGID_FLEX::OnCellChanged( wxGridEvent& aEvent )
{
    // Resolve the page from the grid that raised the event, not the visible
    // tab: a pending edit can be committed from TransferDataFromWindow after
    // the book has moved on.
    wxGrid* eventGrid = dynamic_cast<wxGrid*>( aEvent.GetEventObject() );
    int     page = m_book->GetSelection();

    if( eventGrid == m_regions )         page = 0;
    else if( eventGrid == m_stacks )     page = 1;
    else if( eventGrid == m_stiffeners ) page = 2;
    else if( eventGrid == m_coverlays )  page = 3;
    else if( eventGrid == m_bends )      page = 4;

    wxGrid* grid = page == 0 ? m_regions : page == 1 ? m_stacks : page == 2 ? m_stiffeners
                 : page == 3 ? m_coverlays : m_bends;
    std::vector<RIGID_FLEX_UI_RECORD>& records = page == 0 ? m_regionData : page == 1 ? m_stackData
                                               : page == 2 ? m_stiffenerData
                                               : page == 3 ? m_coverlayData : m_bendData;

    if( aEvent.GetRow() < 0 || aEvent.GetRow() >= (int) records.size() )
    {
        aEvent.Skip();
        return;
    }

    auto& record = records.at( aEvent.GetRow() );
    wxString* fields[] = { &record.name, &record.type, &record.stack, &record.geometry, &record.details, &record.extra };
    // Bend columns 4.. are split views of record.details; handled below.
    if( aEvent.GetCol() < 6 && !( page == 4 && aEvent.GetCol() >= 4 ) )
        *fields[aEvent.GetCol()] = grid->GetCellValue( aEvent.GetRow(), aEvent.GetCol() );
    // Keep the noncommitting preview synchronized with geometry edits.
    if( page == 0 && aEvent.GetCol() == 3 && aEvent.GetRow() < (int) m_stagedStructure.regions.size() )
    { BOARD_STRUCTURE_POLYGON p; if( parsePolygon( record.geometry, p ) ) m_stagedStructure.regions[aEvent.GetRow()].shape.outline = p.outline; }
    if( page == 2 && aEvent.GetCol() == 3 && aEvent.GetRow() < (int) m_stagedStructure.stiffeners.size() )
    { BOARD_STRUCTURE_POLYGON p; if( parsePolygon( record.geometry.AfterFirst( '|' ), p ) ) m_stagedStructure.stiffeners[aEvent.GetRow()].shape.outline = p.outline; }
    if( page == 3 && aEvent.GetCol() == 3 && aEvent.GetRow() < (int) m_stagedStructure.coverlays.size() )
    { BOARD_STRUCTURE_POLYGON p; if( parsePolygon( record.geometry.AfterFirst( '|' ), p ) ) m_stagedStructure.coverlays[aEvent.GetRow()].coverage.outline = p.outline; }
    if( page == 4 && aEvent.GetCol() >= 4 )
    {
        // Fold order, axis, moving side and neutral axis are edited in their
        // own columns and kept in the record's compact details form.
        const int      row = aEvent.GetRow();
        const wxString neutral = grid->GetCellValue( row, 7 ).Lower().StartsWith( wxS( "auto" ) )
                                         ? wxString( wxS( "-1" ) )
                                         : grid->GetCellValue( row, 7 );
        record.details = wxString::Format( wxS( "sequence %s; axis %s; side %s; neutral %s" ),
                                           grid->GetCellValue( row, 4 ), grid->GetCellValue( row, 5 ),
                                           grid->GetCellValue( row, 6 ).Lower(), neutral );
        record.extra.clear();
    }
    if( page == 4 && aEvent.GetCol() >= 4 && aEvent.GetRow() < (int) m_stagedStructure.bends.size() )
    { double x1=0,y1=0,x2=0,y2=0; if( sscanf( record.details.ToUTF8().data(), "sequence %*d; axis %lf,%lf -> %lf,%lf", &x1,&y1,&x2,&y2 ) == 4 ) { m_stagedStructure.bends[aEvent.GetRow()].start = VECTOR2I( KiROUND(x1*1e6),KiROUND(y1*1e6) ); m_stagedStructure.bends[aEvent.GetRow()].end = VECTOR2I( KiROUND(x2*1e6),KiROUND(y2*1e6) ); } }
    MarkChanged();
    aEvent.Skip();
}

void PANEL_SETUP_RIGID_FLEX::MarkChanged()
{
    wxString error;
    Validate( &error );
    m_validation->SetValue( error.empty() ? _( "No structural errors" ) : error );
    m_preview->Refresh();
}

void PANEL_SETUP_RIGID_FLEX::OnPreviewPaint( wxPaintEvent& )
{
    wxAutoBufferedPaintDC dc( m_preview );
    dc.SetBackground( wxBrush( m_preview->GetBackgroundColour() ) );
    dc.Clear();
    const wxSize size = m_preview->GetClientSize();
    const BOARD_STRUCTURE& st = m_stagedStructure;
    const wxColour text( 200, 200, 200 ), rigidFill( 150, 110, 60 ), flexFill( 60, 140, 175 );
    dc.SetFont( wxFont( wxFontInfo( 8 ) ) );

    // ---- Planform (left): regions filled by kind, bends, stiffeners, coverlay ----
    const int planW = std::max( 200, size.x * 2 / 5 );
    int minX = 0, minY = 0, maxX = 1, maxY = 1;
    bool havePoint = false;
    auto visit = [&]( const VECTOR2I& p )
    {
        if( !havePoint ) minX = maxX = p.x, minY = maxY = p.y, havePoint = true;
        else minX = std::min( minX, p.x ), minY = std::min( minY, p.y ),
             maxX = std::max( maxX, p.x ), maxY = std::max( maxY, p.y );
    };
    for( const auto& r : st.regions ) for( const auto& p : r.shape.outline ) visit( p );
    const double scale = std::max( 1e-12, std::min( ( planW - 30.0 ) / std::max( 1, maxX - minX ),
                                                    ( size.y - 50.0 ) / std::max( 1, maxY - minY ) ) );
    auto map = [&]( const VECTOR2I& p )
    { return wxPoint( 15 + KiROUND( ( p.x - minX ) * scale ), 15 + KiROUND( ( p.y - minY ) * scale ) ); };
    auto drawPoly = [&]( const std::vector<VECTOR2I>& pts )
    {
        if( pts.size() < 3 ) return;
        std::vector<wxPoint> mapped;
        for( const auto& p : pts ) mapped.push_back( map( p ) );
        dc.DrawPolygon( (int) mapped.size(), mapped.data() );
    };
    dc.SetPen( wxPen( wxColour( 230, 230, 230 ), 1 ) );
    for( const auto& r : st.regions )
    {
        const auto* stack = st.StackForRegion( r );
        const bool flex = stack && stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX;
        dc.SetBrush( wxBrush( flex ? flexFill : rigidFill ) );
        drawPoly( r.shape.outline );
    }
    dc.SetBrush( *wxTRANSPARENT_BRUSH );
    dc.SetPen( wxPen( wxColour( 230, 170, 40 ), 1, wxPENSTYLE_SHORT_DASH ) );
    for( const auto& c : st.coverlays ) drawPoly( c.coverage.outline );
    dc.SetPen( wxPen( wxColour( 110, 220, 110 ), 2 ) );
    for( const auto& c : st.coverlays ) for( const auto& o : c.openings ) drawPoly( o.outline );
    dc.SetPen( wxPen( wxColour( 200, 120, 230 ), 2 ) );
    for( const auto& s : st.stiffeners ) drawPoly( s.shape.outline );
    for( const auto& b : st.bends )
    {
        BOARD_STRUCTURE_POLYGON strip;
        if( st.BendStrip( b, strip ) )
        {
            dc.SetPen( *wxTRANSPARENT_PEN );
            dc.SetBrush( wxBrush( wxColour( 250, 220, 40, 150 ) ) );
            drawPoly( strip.outline );
        }
        dc.SetPen( wxPen( wxColour( 255, 230, 40 ), 2 ) );
        dc.DrawLine( map( b.start ), map( b.end ) );
        dc.SetTextForeground( wxColour( 255, 230, 40 ) );
        dc.DrawText( wxString::Format( wxS( "%s %+.0f deg" ), wxString::FromUTF8( b.id ), b.angle_degrees ),
                     map( b.start ) + wxPoint( -10, 2 ) );
    }
    dc.SetTextForeground( text );
    dc.DrawText( _( "Rigid / flex regions, bend zones, stiffeners, coverlay" ), 15, size.y - 18 );

    // ---- Multi-zone cross-section (right): every sub-stack on a shared Z axis ----
    struct PLY { const BOARD_STRUCTURE_MATERIAL* m; int64_t z; int cu; };
    struct COLUMN { wxString title; wxString subtitle; std::vector<PLY> plies; };
    std::vector<COLUMN> columns;
    std::vector<BOARD_STRUCTURE_MATERIAL> extraMaterials;
    extraMaterials.reserve( st.stiffeners.size() * 2 + st.coverlays.size() * 2 + 8 );
    int64_t zMin = 0, zMax = 0;
    auto stackColumn = [&]( const BOARD_STRUCTURE_STACK& aStack, const wxString& aTitle )
    {
        COLUMN column{ aTitle, wxString::Format( wxS( "%s %.3f mm" ),
                                                 aStack.kind == BOARD_STRUCTURE_STACK_KIND::FLEX ? _( "Flex" ) : _( "Rigid" ),
                                                 BOARD_STRUCTURE::StackThicknessMm( aStack ) ), {} };
        for( const auto& l : aStack.layers )
            for( const auto& m : aStack.materials )
                if( m.id == l.material_id )
                    column.plies.push_back( { &m, l.z_offset_nm, l.global_copper_layer } );
        return column;
    };
    for( const auto& stack : st.stacks )
    {
        COLUMN column = stackColumn( stack, wxString::FromUTF8( stack.name ) );
        // Coverlay laminated on any region of this stack is part of its finished build.
        int64_t lo = 0, hi = 0, added = 0;
        for( const PLY& p : column.plies ) lo = std::min( lo, p.z ), hi = std::max( hi, p.z + p.m->thickness_nm );
        for( bool top : { true, false } )
        {
            for( const auto& c : st.coverlays )
            {
                bool onStack = false;
                for( const auto& r : st.regions )
                    if( r.id == c.region_id && r.stack_id == stack.id ) onStack = true;
                if( !onStack || c.top != top ) continue;
                BOARD_STRUCTURE_MATERIAL film;
                film.category = "coverlay";
                film.material = c.material;
                film.thickness_nm = c.thickness_nm + c.adhesive_thickness_nm;
                extraMaterials.push_back( film );
                column.plies.push_back( { &extraMaterials.back(), top ? hi : lo - film.thickness_nm, -1 } );
                added += film.thickness_nm;
                break;
            }
        }
        if( added > 0 )
            column.subtitle += wxString::Format( wxS( "\n+ coverlay = %.3f mm" ),
                                                 BOARD_STRUCTURE::StackThicknessMm( stack ) + added * 1e-6 );
        columns.push_back( column );
    }
    for( const auto& s : st.stiffeners )
    {
        const BOARD_STRUCTURE_STACK* parent = nullptr;
        for( const auto& r : st.regions ) if( r.id == s.region_id ) parent = st.StackForRegion( r );
        if( !parent ) continue;
        COLUMN column = stackColumn( *parent, wxString::FromUTF8( s.id ) );
        int64_t lo = 0, hi = 0;
        for( const PLY& p : column.plies ) lo = std::min( lo, p.z ), hi = std::max( hi, p.z + p.m->thickness_nm );
        BOARD_STRUCTURE_MATERIAL adhesive;
        adhesive.category = "adhesive";
        adhesive.material = s.adhesive;
        adhesive.thickness_nm = s.adhesive_thickness_nm;
        BOARD_STRUCTURE_MATERIAL plate;
        plate.category = "stiffener";
        plate.material = s.material;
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
                                            wxString::FromUTF8( s.material ).BeforeFirst( ' ' ), s.thickness_nm * 1e-6 );
        columns.push_back( column );
    }
    for( const COLUMN& c : columns )
        for( const PLY& p : c.plies )
            zMin = std::min( zMin, p.z ), zMax = std::max( zMax, p.z + p.m->thickness_nm );
    if( columns.empty() || zMax <= zMin ) return;

    const int left = planW + 40, top = 22, bottom = size.y - 52;
    const int colW = std::max( 40, std::min( 110, ( size.x - left - 80 ) / (int) columns.size() - 22 ) );
    const int colStep = colW + 22;
    const double zs = ( bottom - top ) / double( zMax - zMin );
    auto yOf = [&]( int64_t z ) { return top + KiROUND( ( zMax - z ) * zs ); };
    dc.SetTextForeground( text );
    dc.DrawText( _( "Multi-zone cross-section (shared Z, to scale)" ), left, 4 );
    // Z = 0 datum: the common flex core centre.
    dc.SetPen( wxPen( wxColour( 120, 120, 120 ), 1, wxPENSTYLE_DOT ) );
    dc.DrawLine( left - 6, yOf( 0 ), left + (int) columns.size() * colStep, yOf( 0 ) );
    for( size_t i = 0; i < columns.size(); ++i )
    {
        const int x = left + (int) i * colStep;
        for( const PLY& p : columns[i].plies )
        {
            const int y1 = yOf( p.z + p.m->thickness_nm ), y2 = yOf( p.z );
            dc.SetPen( wxPen( wxColour( 40, 40, 40 ), 1 ) );
            dc.SetBrush( wxBrush( plyColour( *p.m ) ) );
            dc.DrawRectangle( x, y1, colW, std::max( 2, y2 - y1 ) );
        }
        dc.SetTextForeground( text );
        dc.DrawText( columns[i].title, x, bottom + 3 );
        dc.SetTextForeground( wxColour( 160, 160, 160 ) );
        int lineY = bottom + 16;
        for( const wxString& captionLine : wxSplit( columns[i].subtitle, '\n', '\0' ) )
        {
            dc.DrawText( captionLine, x, lineY );
            lineY += dc.GetCharHeight();
        }
    }
    // Copper layer names at the right of the last column, aligned to their Z.
    std::set<int> named;
    const int labelX = left + (int) columns.size() * colStep - 14;
    dc.SetTextForeground( wxColour( 220, 150, 90 ) );
    for( const COLUMN& c : columns )
        for( const PLY& p : c.plies )
            if( p.cu >= 0 && named.insert( p.cu ).second && m_board )
                dc.DrawText( m_board->GetLayerName( static_cast<PCB_LAYER_ID>( p.cu ) ), labelX,
                             yOf( p.z ) - dc.GetCharHeight() / 2 - 2 );
}

bool PANEL_SETUP_RIGID_FLEX::Validate( wxString* aError ) const
{
    for( const auto& region : m_regionData )
    {
        BOARD_STRUCTURE_POLYGON polygon;
        if( region.name.empty() || region.stack.empty() || !parsePolygon( region.geometry, polygon ) )
        { if( aError ) *aError = _( "Each region needs a name, stack, and valid polygon." ); return false; }
    }
    for( const auto& stack : m_stackData )
    {
        double thickness = 0;
        if( stack.name.empty() || !strictDouble( stack.details, thickness ) || thickness <= 0 )
        { if( aError ) *aError = _( "Each stack needs a name and positive thickness." ); return false; }
        wxStringTokenizer copper( stack.stack, "," );
        while( copper.HasMoreTokens() )
        {
            const wxString token = copper.GetNextToken().Trim().Trim( false );
            long layer = -1;
            if( !token.ToLong( &layer ) )
                layer = m_board ? m_board->GetLayerID( token ) : -1;
            if( layer < 0 || layer >= PCB_LAYER_ID_COUNT || !IsCopperLayer( layer ) )
            { if( aError ) *aError = _( "Stack copper layers must be copper layer names." ); return false; }
        }
    }
    for( const auto& stiffener : m_stiffenerData )
    {
        double thickness = 0; if( !strictDouble( stiffener.details.AfterFirst( ';' ).Trim( false ).BeforeFirst( ' ' ), thickness ) || thickness <= 0 )
        { if( aError ) *aError = _( "Stiffener thickness must be positive and numeric." ); return false; }
    }
    for( const auto& coverlay : m_coverlayData )
    {
        double registration = 0;
        if( !strictDouble( afterWord( coverlay.details, "registration" ).BeforeFirst( ' ' ), registration ) || registration < 0 )
        { if( aError ) *aError = _( "Coverlay registration tolerance must be numeric." ); return false; }
    }
    for( const auto& bend : m_bendData )
    {
        if( bend.name.empty() ) { if( aError ) *aError = _( "Bend needs a name" ); return false; }
        double angle = 0, radius = 0;
        if( !strictDouble( bend.stack.BeforeFirst( ' ' ), angle ) || !strictDouble( bend.geometry.BeforeFirst( ' ' ), radius ) || radius <= 0 )
        { if( aError ) *aError = _( "Bend angle and radius must be numeric; radius must be positive." ); return false; }
    }
    if( aError ) aError->clear();
    return true;
}

bool PANEL_SETUP_RIGID_FLEX::TransferDataFromWindow()
{
    // The records are the editable model: every cell edit, Add and the stack
    // layer editor update them as they happen (OnCellChanged and friends).
    // Several columns only *display* a summary of the record (polygon sizes,
    // stack/region names, split bend fields), so copying cells back here would
    // overwrite real data with display text.  This runs on every page change
    // of Board Setup as well as on OK, so it must be idempotent: just commit
    // a cell editor that is still open, which raises EVT_GRID_CELL_CHANGED.
    for( wxGrid* grid : { m_regions, m_stacks, m_stiffeners, m_coverlays, m_bends } )
    {
        if( grid->IsCellEditControlShown() )
        {
            grid->SaveEditControlValue();
            grid->HideCellEditControl();
        }
    }

    wxString error;
    if( !Validate( &error ) ) { m_validation->SetValue( error ); return false; }
    if( !m_board ) return true;
    BOARD_STRUCTURE& structure = m_stagedStructure;
    // The native model retains geometry and physical values.  This page edits
    // the human-facing names/links and leaves geometry-authoritative fields to
    // the structure tools, avoiding accidental loss of polygon data.
    for( size_t i = 0; i < m_stackData.size() && i < structure.stacks.size(); ++i )
    {
        structure.stacks[i].name = m_stackData[i].name.ToUTF8().data();
        structure.stacks[i].continuity_id = m_stackData[i].extra.ToUTF8().data();
        structure.stacks[i].kind = m_stackData[i].type.CmpNoCase( _( "Flex" ) ) == 0
                                           ? BOARD_STRUCTURE_STACK_KIND::FLEX
                                           : BOARD_STRUCTURE_STACK_KIND::RIGID;
        // A stack row is intentionally a compact editor: the material column
        // accepts a semicolon-separated material list, preserving existing
        // material thicknesses when no numeric replacement was entered.
        structure.stacks[i].copper_layers.clear();
        wxStringTokenizer copper( m_stackData[i].stack, "," );
        while( copper.HasMoreTokens() )
        {
            // Accept board layer names (as displayed) or numeric layer IDs.
            const wxString token = copper.GetNextToken().Trim().Trim( false );
            long layer = -1;
            if( !token.ToLong( &layer ) )
                layer = m_board ? m_board->GetLayerID( token ) : -1;
            if( layer >= 0 && IsCopperLayer( static_cast<int>( layer ) ) )
                structure.stacks[i].copper_layers.push_back( layer );
        }
    }
    for( size_t i = 0; i < m_regionData.size() && i < structure.regions.size(); ++i )
    {
        structure.regions[i].name = m_regionData[i].name.ToUTF8().data();
        structure.regions[i].stack_id = m_regionData[i].stack.ToUTF8().data();
        for( const BOARD_STRUCTURE_STACK& stack : structure.stacks )
            if( stack.name == structure.regions[i].stack_id )
                structure.regions[i].stack_id = stack.id;
        BOARD_STRUCTURE_POLYGON polygon;
        if( parsePolygon( m_regionData[i].geometry, polygon ) ) structure.regions[i].shape.outline = polygon.outline;
    }
    for( size_t i = 0; i < m_stiffenerData.size() && i < structure.stiffeners.size(); ++i )
    {
        auto& item = structure.stiffeners[i];
        wxString geometry = m_stiffenerData[i].geometry;
        item.region_id = geometry.BeforeFirst( '|' ).Trim().ToUTF8().data();
        BOARD_STRUCTURE_POLYGON polygon;
        if( parsePolygon( geometry.AfterFirst( '|' ), polygon ) ) item.shape.outline = polygon.outline;
        item.material = m_stiffenerData[i].stack.ToUTF8().data();
        item.top = m_stiffenerData[i].type.CmpNoCase( _( "Bottom" ) ) != 0;
        wxString stiffDetails = m_stiffenerData[i].details;
        item.adhesive = stiffDetails.BeforeFirst( ';' ).Trim().ToUTF8().data();
        double t = 0, minT = 0, maxT = 0;
        strictDouble( stiffDetails.AfterFirst( ';' ).Trim( false ).BeforeFirst( ' ' ), t );
        wxString range = stiffDetails.AfterFirst( '[' ).BeforeLast( ']' );
        if( !range.empty() && sscanf( range.ToUTF8().data(), "%lf..%lf", &minT, &maxT ) != 2 ) return false;
        item.thickness_nm = KiROUND( t * 1e6 ); item.min_thickness_nm = KiROUND( minT * 1e6 ); item.max_thickness_nm = KiROUND( maxT * 1e6 );
        double adhesiveThickness = 0; strictDouble( afterWord( stiffDetails, "adhesive" ).BeforeFirst( ' ' ), adhesiveThickness );
        item.adhesive_thickness_nm = KiROUND( adhesiveThickness * 1e6 );
    }
    for( size_t i = 0; i < m_coverlayData.size() && i < structure.coverlays.size(); ++i )
    {
        auto& item = structure.coverlays[i];
        wxString geometry = m_coverlayData[i].geometry;
        item.region_id = geometry.BeforeFirst( '|' ).Trim().ToUTF8().data();
        BOARD_STRUCTURE_POLYGON polygon;
        if( parsePolygon( geometry.AfterFirst( '|' ), polygon ) ) item.coverage.outline = polygon.outline;
        item.material = m_coverlayData[i].stack.ToUTF8().data();
        item.top = m_coverlayData[i].type.CmpNoCase( _( "Bottom" ) ) != 0;
        wxString coverDetails = m_coverlayData[i].details;
        item.adhesive = coverDetails.BeforeFirst( ';' ).Trim().ToUTF8().data();
        double registration = 0; strictDouble( afterWord( coverDetails, "registration" ).BeforeFirst( ' ' ), registration );
        item.registration_tolerance_nm = KiROUND( registration * 1e6 );
        double coverThickness = 0, coverAdhesive = 0;
        strictDouble( afterWord( coverDetails, "thickness" ).BeforeFirst( ' ' ), coverThickness );
        strictDouble( afterWord( coverDetails, "adhesive" ).BeforeFirst( ' ' ), coverAdhesive );
        item.thickness_nm = KiROUND( coverThickness * 1e6 ); item.adhesive_thickness_nm = KiROUND( coverAdhesive * 1e6 );
    }
    for( size_t i = 0; i < m_bendData.size() && i < structure.bends.size(); ++i )
    {
        structure.bends[i].region_id = m_bendData[i].type.ToUTF8().data();
        for( const BOARD_STRUCTURE_REGION& region : structure.regions )
            if( region.name == structure.bends[i].region_id )
                structure.bends[i].region_id = region.id;
        double angle = 0, radius = 0;
        if( sscanf( m_bendData[i].stack.ToUTF8().data(), "%lf", &angle ) == 1 ) structure.bends[i].angle_degrees = angle;
        if( sscanf( m_bendData[i].geometry.ToUTF8().data(), "%lf", &radius ) == 1 ) structure.bends[i].inner_radius_mm = radius;
        double x1 = 0, y1 = 0, x2 = 0, y2 = 0;
        int sequence = 0; char side[16] = {}; double neutral = -1;
        const int parsed = sscanf( m_bendData[i].details.ToUTF8().data(),
                                   "sequence %d; axis %lf,%lf -> %lf,%lf; side %15[^;]; neutral %lf", &sequence,
                                   &x1, &y1, &x2, &y2, side, &neutral );
        if( parsed >= 5 )
        {
            structure.bends[i].sequence = sequence;
            if( side[0] ) structure.bends[i].moving_side_left = strcmp( side, "right" ) != 0;
            // An explicit neutral field applies both ways: >= 0 is an offset,
            // < 0 returns the bend to the automatic t/2 neutral axis.
            if( parsed == 7 ) structure.bends[i].neutral_axis_offset_mm = neutral < 0 ? -1.0 : neutral;
            structure.bends[i].start = VECTOR2I( KiROUND( x1 * 1e6 ), KiROUND( y1 * 1e6 ) );
            structure.bends[i].end = VECTOR2I( KiROUND( x2 * 1e6 ), KiROUND( y2 * 1e6 ) );
        }
    }
    const BOARD_STRUCTURE_VALIDATION structuralValidation = structure.Validate();
    if( !structuralValidation.IsValid() )
    {
        wxString message;
        for( const std::string& item : structuralValidation.errors )
        {
            if( !message.empty() ) message += "\n";
            message += wxString::FromUTF8( item );
        }
        m_validation->SetValue( message );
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

static void loadGrid( wxGrid* grid, const std::vector<RIGID_FLEX_UI_RECORD>& records )
{
    if( grid->GetNumberRows() ) grid->DeleteRows( 0, grid->GetNumberRows() );
    grid->AppendRows( records.size() );
    for( size_t row = 0; row < records.size(); ++row )
    {
        const auto& r = records[row];
        grid->SetCellValue( row, 0, r.name ); grid->SetCellValue( row, 1, r.type );
        grid->SetCellValue( row, 2, r.stack ); grid->SetCellValue( row, 3, r.geometry );
        grid->SetCellValue( row, 4, r.details );
        if( grid->GetNumberCols() > 5 ) grid->SetCellValue( row, 5, r.extra );
    }
}

void PANEL_SETUP_RIGID_FLEX::LoadRecords( const std::vector<RIGID_FLEX_UI_RECORD>& aRegions,
                                          const std::vector<RIGID_FLEX_UI_RECORD>& aStacks,
                                          const std::vector<RIGID_FLEX_UI_RECORD>& aStiffeners,
                                          const std::vector<RIGID_FLEX_UI_RECORD>& aCoverlays,
                                          const std::vector<RIGID_FLEX_UI_RECORD>& aBends )
{
    m_regionData = aRegions; m_stackData = aStacks; m_stiffenerData = aStiffeners;
    m_coverlayData = aCoverlays; m_bendData = aBends;
    loadGrid( m_regions, m_regionData ); loadGrid( m_stacks, m_stackData );
    for( int row = 0; row < m_stacks->GetNumberRows(); ++row )
    {
        m_stacks->SetReadOnly( row, 2 );
        m_stacks->SetReadOnly( row, 3 );
        m_stacks->SetReadOnly( row, 4 );
    }
    loadGrid( m_stiffeners, m_stiffenerData ); loadGrid( m_coverlays, m_coverlayData ); loadGrid( m_bends, m_bendData );
    for( int row = 0; row < m_stiffeners->GetNumberRows(); ++row )
        m_stiffeners->SetReadOnly( row, 0 );
    for( int row = 0; row < m_regions->GetNumberRows(); ++row )
    {
        m_regions->SetReadOnly( row, 1 );
        m_regions->SetReadOnly( row, 4 );
    }

    // Present ids and raw coordinate strings in readable form.  The records
    // keep the editable values; outlines are edited with the canvas tools.
    wxArrayString stackNames;
    for( const BOARD_STRUCTURE_STACK& stack : m_stagedStructure.stacks )
        stackNames.Add( wxString::FromUTF8( stack.name ) );
    for( int row = 0; row < m_regions->GetNumberRows() && row < (int) m_stagedStructure.regions.size(); ++row )
    {
        const BOARD_STRUCTURE_REGION& region = m_stagedStructure.regions[row];
        if( const BOARD_STRUCTURE_STACK* stack = m_stagedStructure.StackForRegion( region ) )
            m_regions->SetCellValue( row, 2, wxString::FromUTF8( stack->name ) );
        m_regions->SetCellEditor( row, 2, new wxGridCellChoiceEditor( stackNames ) );
        m_regions->SetCellValue( row, 3, polygonSummary( region.shape ) );
        m_regions->SetReadOnly( row, 3 );
    }
    auto regionName = [&]( const std::string& aId )
    {
        for( const BOARD_STRUCTURE_REGION& region : m_stagedStructure.regions )
            if( region.id == aId )
                return wxString::FromUTF8( region.name );
        return wxString::FromUTF8( aId );
    };
    for( int row = 0; row < m_stiffeners->GetNumberRows() && row < (int) m_stagedStructure.stiffeners.size(); ++row )
    {
        const BOARD_STRUCTURE_STIFFENER& item = m_stagedStructure.stiffeners[row];
        m_stiffeners->SetCellValue( row, 3, regionName( item.region_id ) + wxS( " | " ) + polygonSummary( item.shape, false ) );
        m_stiffeners->SetReadOnly( row, 3 );
    }
    for( int row = 0; row < m_coverlays->GetNumberRows() && row < (int) m_stagedStructure.coverlays.size(); ++row )
    {
        const BOARD_STRUCTURE_COVERLAY& item = m_stagedStructure.coverlays[row];
        m_coverlays->SetCellValue( row, 0, wxString::FromUTF8( item.id ) );
        m_coverlays->SetCellValue( row, 3, wxString::Format( _( "%s | %s, %s" ), regionName( item.region_id ),
                                                             polygonSummary( item.coverage, false ),
                                                             item.openings.empty()        ? _( "no openings" )
                                                             : item.openings.size() == 1 ? _( "1 opening" )
                                                                                         : wxString::Format( _( "%zu openings" ),
                                                                                                             item.openings.size() ) ) );
        m_coverlays->SetReadOnly( row, 0 );
        m_coverlays->SetReadOnly( row, 3 );
    }
    wxArrayString sides;
    sides.Add( wxS( "left" ) );
    sides.Add( wxS( "right" ) );
    for( int row = 0; row < m_bends->GetNumberRows() && row < (int) m_stagedStructure.bends.size(); ++row )
    {
        const BOARD_STRUCTURE_BEND& bend = m_stagedStructure.bends[row];
        m_bends->SetCellValue( row, 1, regionName( bend.region_id ) );
        m_bends->SetCellValue( row, 4, wxString::Format( wxS( "%d" ), bend.sequence ) );
        m_bends->SetCellValue( row, 5, wxString::Format( wxS( "%.4f,%.4f -> %.4f,%.4f" ), bend.start.x / 1e6,
                                                         bend.start.y / 1e6, bend.end.x / 1e6, bend.end.y / 1e6 ) );
        m_bends->SetCellValue( row, 6, bend.moving_side_left ? wxS( "left" ) : wxS( "right" ) );
        m_bends->SetCellEditor( row, 6, new wxGridCellChoiceEditor( sides ) );
        m_bends->SetCellValue( row, 7, bend.neutral_axis_offset_mm < 0
                                               ? _( "auto (t/2)" )
                                               : wxString::Format( wxS( "%.4f" ), bend.neutral_axis_offset_mm ) );
    }
    for( wxGrid* grid : { m_regions, m_stacks, m_stiffeners, m_coverlays, m_bends } )
    {
        grid->AutoSizeColumns( false );
        for( int col = 0; col < grid->GetNumberCols(); ++col )
            grid->SetColSize( col, std::max( grid->GetColSize( col ) + 16, 90 ) );
    }

    // Long material names wrap rather than pushing the last column off the page.
    for( wxGrid* grid : { m_stiffeners, m_coverlays } )
    {
        grid->SetColSize( 2, std::min( grid->GetColSize( 2 ), 230 ) );
        grid->SetDefaultCellOverflow( false );
    }
}

void PANEL_SETUP_RIGID_FLEX::GetRecords( std::vector<RIGID_FLEX_UI_RECORD>& aRegions,
                                         std::vector<RIGID_FLEX_UI_RECORD>& aStacks,
                                         std::vector<RIGID_FLEX_UI_RECORD>& aStiffeners,
                                         std::vector<RIGID_FLEX_UI_RECORD>& aCoverlays,
                                         std::vector<RIGID_FLEX_UI_RECORD>& aBends ) const
{ aRegions = m_regionData; aStacks = m_stackData; aStiffeners = m_stiffenerData; aCoverlays = m_coverlayData; aBends = m_bendData; }
