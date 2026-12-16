/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "dialog_structure_properties.h"

#include <bitmaps.h>
#include <board_structure.h>
#include <confirm.h>
#include <dialog_shim.h>
#include <eda_draw_frame.h>
#include <math/util.h>
#include <widgets/unit_binder.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

namespace
{

class DIALOG_STRUCTURE_PROPERTIES : public DIALOG_SHIM
{
public:
    DIALOG_STRUCTURE_PROPERTIES( wxWindow* aParent, BOARD_STRUCTURE& aStructure, int aCategory,
                                 size_t aIndex ) :
            DIALOG_SHIM( aParent, wxID_ANY,
                         aCategory == 0   ? _( "Region Properties" )
                         : aCategory == 2 ? _( "Stiffener Properties" )
                                          : _( "Bend Properties" ),
                         wxDefaultPosition, wxDefaultSize,
                         wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER,
                         wxS( "RigidFlexFeatureProperties" ) ),
            m_structure( aStructure ),
            m_category( aCategory ),
            m_index( aIndex ),
            m_drawFrame( dynamic_cast<EDA_DRAW_FRAME*>( aParent ) )
    {
        auto* root = new wxBoxSizer( wxVERTICAL );
        auto* grid = new wxFlexGridSizer( 3, 8, 10 );
        grid->AddGrowableCol( 1 );

        auto addText = [&]( const wxString& aLabel, const wxString& aValue ) -> wxTextCtrl*
        {
            grid->Add( new wxStaticText( this, wxID_ANY, aLabel ), 0, wxALIGN_CENTER_VERTICAL );
            auto* ctrl = new wxTextCtrl( this, wxID_ANY, aValue, wxDefaultPosition,
                                         wxSize( 220, -1 ) );
            grid->Add( ctrl, 1, wxEXPAND );
            grid->AddSpacer( 0 );
            return ctrl;
        };

        auto addChoice = [&]( const wxString& aLabel, const wxArrayString& aValues,
                              int aSelected ) -> wxChoice*
        {
            grid->Add( new wxStaticText( this, wxID_ANY, aLabel ), 0, wxALIGN_CENTER_VERTICAL );
            auto* ctrl = new wxChoice( this, wxID_ANY, wxDefaultPosition, wxDefaultSize, aValues );
            if( aSelected != wxNOT_FOUND )
                ctrl->SetSelection( aSelected );
            grid->Add( ctrl, 1, wxEXPAND );
            grid->AddSpacer( 0 );
            return ctrl;
        };

        auto addDistance = [&]( const wxString& aLabel, int64_t aNmValue,
                                std::unique_ptr<UNIT_BINDER>& aBinder,
                                wxTextCtrl*& aFallbackText )
        {
            auto* lbl = new wxStaticText( this, wxID_ANY, aLabel );
            auto* txt = new wxTextCtrl( this, wxID_ANY, wxEmptyString, wxDefaultPosition,
                                        wxSize( 160, -1 ) );
            auto* unit = new wxStaticText( this, wxID_ANY, wxS( "mm" ) );

            grid->Add( lbl, 0, wxALIGN_CENTER_VERTICAL );
            grid->Add( txt, 1, wxEXPAND );
            grid->Add( unit, 0, wxALIGN_CENTER_VERTICAL );

            if( m_drawFrame )
            {
                aBinder = std::make_unique<UNIT_BINDER>( m_drawFrame, lbl, txt, unit );
                aBinder->SetValue( aNmValue );
            }
            else
            {
                txt->SetValue( wxString::FromCDouble( aNmValue * 1e-6, 4 ) );
            }

            aFallbackText = txt;
        };

        auto addAngle = [&]( const wxString& aLabel, double aDegrees,
                             std::unique_ptr<UNIT_BINDER>& aBinder, wxTextCtrl*& aFallbackText )
        {
            auto* lbl  = new wxStaticText( this, wxID_ANY, aLabel );
            auto* txt  = new wxTextCtrl( this, wxID_ANY, wxEmptyString, wxDefaultPosition,
                                         wxSize( 160, -1 ) );
            auto* unit = new wxStaticText( this, wxID_ANY, wxS( "°" ) );

            grid->Add( lbl, 0, wxALIGN_CENTER_VERTICAL );
            grid->Add( txt, 1, wxEXPAND );
            grid->Add( unit, 0, wxALIGN_CENTER_VERTICAL );

            if( m_drawFrame )
            {
                aBinder = std::make_unique<UNIT_BINDER>( m_drawFrame, lbl, txt, unit );
                aBinder->SetUnits( EDA_UNITS::DEGREES );
                aBinder->SetPrecision( 2 );
                aBinder->SetDoubleValue( aDegrees );
            }
            else
            {
                txt->SetValue( wxString::FromCDouble( aDegrees, 2 ) );
            }

            aFallbackText = txt;
        };

        if( m_category == 0 )
        {
            const auto& item = m_structure.regions.at( m_index );
            m_name           = addText( _( "Name:" ), wxString::FromUTF8( item.name ) );

            wxArrayString names;
            int           selected = wxNOT_FOUND;

            for( const auto& s : m_structure.stacks )
            {
                if( s.id == item.stack_id )
                    selected = static_cast<int>( names.size() );

                names.Add( wxString::FromUTF8( s.name )
                           + ( s.kind == BOARD_STRUCTURE_STACK_KIND::FLEX ? _( " (Flex)" )
                                                                          : _( " (Rigid)" ) ) );
                m_stackIds.push_back( s.id );
            }

            m_stack = addChoice( _( "Regional stack:" ), names, selected );
        }
        else
        {
            const std::string current = m_category == 2
                                                ? m_structure.stiffeners.at( m_index ).region_id
                                                : m_structure.bends.at( m_index ).region_id;
            wxArrayString     names;
            int               selected = wxNOT_FOUND;

            for( const auto& r : m_structure.regions )
            {
                const auto* s = m_structure.StackForRegion( r );
                if( m_category == 3 && ( !s || s->kind != BOARD_STRUCTURE_STACK_KIND::FLEX ) )
                    continue;

                if( r.id == current )
                    selected = static_cast<int>( names.size() );

                names.Add( wxString::FromUTF8( r.name.empty() ? r.id : r.name ) );
                m_regionIds.push_back( r.id );
            }

            m_region = addChoice( _( "Region:" ), names, selected );

            if( m_category == 2 )
            {
                const auto& s = m_structure.stiffeners.at( m_index );
                m_material    = addText( _( "Material:" ), wxString::FromUTF8( s.material ) );
                addDistance( _( "Thickness:" ), s.thickness_nm, m_thicknessBinder, m_thicknessCtrl );
                m_adhesive = addText( _( "Adhesive:" ), wxString::FromUTF8( s.adhesive ) );
                addDistance( _( "Adhesive thickness:" ), s.adhesive_thickness_nm,
                             m_adhesiveThicknessBinder, m_adhesiveThicknessCtrl );
                m_side = addChoice( _( "Attachment side:" ), { _( "Top" ), _( "Bottom" ) },
                                    s.top ? 0 : 1 );
            }
            else
            {
                const auto& b = m_structure.bends.at( m_index );
                m_name        = addText( _( "Bend name:" ), wxString::FromUTF8( b.id ) );
                addAngle( _( "Bend angle:" ), b.angle_degrees, m_angleBinder, m_angleCtrl );
                addDistance( _( "Inner radius:" ),
                             static_cast<int64_t>( std::llround( b.inner_radius_mm * 1e6 ) ),
                             m_radiusBinder, m_radiusCtrl );

                grid->Add( new wxStaticText( this, wxID_ANY, _( "Fold order:" ) ), 0,
                           wxALIGN_CENTER_VERTICAL );
                m_sequence = new wxSpinCtrl( this, wxID_ANY, wxEmptyString, wxDefaultPosition,
                                             wxDefaultSize, wxSP_ARROW_KEYS, 0, 10000, b.sequence );
                grid->Add( m_sequence, 1, wxEXPAND );
                grid->AddSpacer( 0 );

                m_side = addChoice( _( "Moving side of axis:" ), { _( "Left" ), _( "Right" ) },
                                    b.moving_side_left ? 0 : 1 );

                grid->Add( new wxStaticText( this, wxID_ANY, _( "Neutral axis:" ) ), 0,
                           wxALIGN_CENTER_VERTICAL );
                m_autoNeutral = new wxCheckBox( this, wxID_ANY, _( "Automatic (t/2)" ) );
                m_autoNeutral->SetValue( b.neutral_axis_offset_mm < 0.0 );
                grid->Add( m_autoNeutral, 1, wxALIGN_CENTER_VERTICAL );
                grid->AddSpacer( 0 );

                addDistance( _( "Neutral axis offset:" ),
                             b.neutral_axis_offset_mm >= 0.0
                                     ? static_cast<int64_t>(
                                               std::llround( b.neutral_axis_offset_mm * 1e6 ) )
                                     : 0,
                             m_neutralBinder, m_neutralCtrl );

                auto syncNeutralEnable = [this]()
                {
                    const bool custom = !m_autoNeutral->GetValue();
                    if( m_neutralBinder )
                        m_neutralBinder->Enable( custom );
                    else if( m_neutralCtrl )
                        m_neutralCtrl->Enable( custom );
                };

                syncNeutralEnable();
                m_autoNeutral->Bind( wxEVT_CHECKBOX,
                                     [syncNeutralEnable]( wxCommandEvent& ) { syncNeutralEnable(); } );
            }
        }

        root->Add( grid, 1, wxEXPAND | wxALL, 12 );

        auto* buttons = new wxBoxSizer( wxHORIZONTAL );
        auto* remove  = new wxButton( this, wxID_ANY, _( "Delete Feature..." ) );
        remove->SetBitmap( KiBitmapBundle( BITMAPS::small_trash ) );
        buttons->Add( remove, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12 );
        buttons->AddStretchSpacer();

        auto* stdBtns = new wxStdDialogButtonSizer;
        stdBtns->AddButton( new wxButton( this, wxID_OK ) );
        stdBtns->AddButton( new wxButton( this, wxID_CANCEL ) );
        stdBtns->Realize();
        buttons->Add( stdBtns, 0, wxALIGN_CENTER_VERTICAL );

        root->Add( buttons, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12 );
        SetSizerAndFit( root );

        if( m_name )
            SetInitialFocus( m_name );

        if( m_category == 0 && !m_structure.boundaries.empty() )
        {
            remove->Disable();
            remove->SetToolTip(
                    _( "Regions are derived from stackup boundaries. Edit or remove a boundary to change the partition." ) );
        }

        remove->Bind( wxEVT_BUTTON, &DIALOG_STRUCTURE_PROPERTIES::onDelete, this );

        finishDialogSettings();
        CentreOnParent();
    }

    bool Changed() const { return m_changed; }

    bool TransferDataFromWindow() override
    {
        BOARD_STRUCTURE next = m_structure;

        auto fail = [&]( const wxString& aText )
        {
            DisplayErrorMessage( this, aText );
            return false;
        };

        auto readMm = []( const std::unique_ptr<UNIT_BINDER>& aBinder, wxTextCtrl* aCtrl,
                          double& aMmOut ) -> bool
        {
            if( aBinder )
            {
                if( aBinder->IsNull() )
                    return false;

                aMmOut = aBinder->GetDoubleValue() * 1e-6;
                return std::isfinite( aMmOut );
            }

            if( !aCtrl )
                return false;

            wxString s = aCtrl->GetValue().Trim( true ).Trim( false );
            return !s.empty() && ( s.ToCDouble( &aMmOut ) || s.ToDouble( &aMmOut ) )
                   && std::isfinite( aMmOut );
        };

        if( m_category == 0 )
        {
            if( m_stack->GetSelection() == wxNOT_FOUND
                || m_name->GetValue().Trim( true ).Trim( false ).empty() )
            {
                return fail( _( "Enter a region name and select a regional stack." ) );
            }

            auto& r    = next.regions.at( m_index );
            r.name     = m_name->GetValue().Trim( true ).Trim( false ).ToUTF8().data();
            r.stack_id = m_stackIds.at( m_stack->GetSelection() );
        }
        else
        {
            if( m_region->GetSelection() == wxNOT_FOUND )
                return fail( _( "Select a region. Bends require a flex region." ) );

            if( m_category == 2 )
            {
                double tMm = 0.0, aMm = 0.0;

                if( m_thicknessBinder
                    && !m_thicknessBinder->Validate( 0.001, 100.0, EDA_UNITS::MM ) )
                {
                    return false;
                }

                if( m_adhesiveThicknessBinder
                    && !m_adhesiveThicknessBinder->Validate( 0.0, 100.0, EDA_UNITS::MM ) )
                {
                    return false;
                }

                if( !readMm( m_thicknessBinder, m_thicknessCtrl, tMm )
                    || !readMm( m_adhesiveThicknessBinder, m_adhesiveThicknessCtrl, aMm )
                    || tMm <= 0.0 || tMm > 100.0 || aMm < 0.0 || aMm > 100.0
                    || m_material->GetValue().Trim( true ).Trim( false ).empty() )
                {
                    return fail(
                            _( "Enter a material and positive thickness; adhesive thickness cannot be negative." ) );
                }

                auto& s               = next.stiffeners.at( m_index );
                s.region_id           = m_regionIds.at( m_region->GetSelection() );
                s.material            = m_material->GetValue().Trim( true ).Trim( false ).ToUTF8().data();
                s.adhesive            = m_adhesive->GetValue().Trim( true ).Trim( false ).ToUTF8().data();
                const int64_t newThk  = static_cast<int64_t>( std::llround( tMm * 1e6 ) );
                if( newThk != s.thickness_nm )
                    s.min_thickness_nm = s.max_thickness_nm = newThk;
                s.thickness_nm          = newThk;
                s.adhesive_thickness_nm = static_cast<int64_t>( std::llround( aMm * 1e6 ) );
                s.top                   = m_side->GetSelection() == 0;
            }
            else
            {
                const wxString bendName = m_name->GetValue().Trim( true ).Trim( false );
                if( bendName.empty() )
                    return fail( _( "Enter a bend name." ) );

                double angleDeg = 0.0;
                if( m_angleBinder )
                {
                    if( !m_angleBinder->Validate( -360.0, 360.0, EDA_UNITS::DEGREES ) )
                        return false;
                    angleDeg = m_angleBinder->GetDoubleValue();
                }
                else
                {
                    wxString s = m_angleCtrl->GetValue().Trim( true ).Trim( false );
                    if( !( s.ToCDouble( &angleDeg ) || s.ToDouble( &angleDeg ) )
                        || !std::isfinite( angleDeg ) || std::abs( angleDeg ) > 360.0 )
                    {
                        return fail( _( "Enter a bend angle between -360° and 360°." ) );
                    }
                }

                if( m_radiusBinder && !m_radiusBinder->Validate( 0.001, 10000.0, EDA_UNITS::MM ) )
                    return false;

                double radiusMm = 0.0;
                if( !readMm( m_radiusBinder, m_radiusCtrl, radiusMm ) || radiusMm <= 0.0
                    || radiusMm > 10000.0 )
                {
                    return fail( _( "Inner bend radius must be positive." ) );
                }

                double neutralMm = -1.0;
                if( !m_autoNeutral->GetValue() )
                {
                    if( m_neutralBinder
                        && !m_neutralBinder->Validate( 0.0, 100.0, EDA_UNITS::MM ) )
                    {
                        return false;
                    }

                    if( !readMm( m_neutralBinder, m_neutralCtrl, neutralMm ) || neutralMm < 0.0 )
                        return fail( _( "Neutral axis offset must be nonnegative." ) );
                }

                auto& b                  = next.bends.at( m_index );
                b.id                     = bendName.ToUTF8().data();
                b.region_id              = m_regionIds.at( m_region->GetSelection() );
                b.angle_degrees          = angleDeg;
                b.inner_radius_mm        = radiusMm;
                b.sequence               = m_sequence->GetValue();
                b.moving_side_left       = m_side->GetSelection() == 0;
                b.neutral_axis_offset_mm = neutralMm;
            }
        }

        const auto validation = next.Validate();
        if( !validation.IsValid() )
            return fail( wxString::FromUTF8( validation.errors.front() ) );

        m_structure = std::move( next );
        m_changed   = true;
        return true;
    }

private:
    void onDelete( wxCommandEvent& )
    {
        const wxString prompt =
                m_category == 0
                        ? _( "Delete this region and its dependent bends, stiffeners, and coverlays?" )
                        : _( "Delete this rigid-flex structure feature?" );

        if( !IsOK( this, prompt ) )
            return;

        if( m_category == 0 )
        {
            const auto id        = m_structure.regions.at( m_index ).id;
            auto       dependent = [&]( const auto& item ) { return item.region_id == id; };
            std::erase_if( m_structure.bends, dependent );
            std::erase_if( m_structure.stiffeners, dependent );
            std::erase_if( m_structure.coverlays, dependent );
            m_structure.regions.erase( m_structure.regions.begin() + m_index );
            std::erase_if( m_structure.region_seeds,
                           [&]( const auto& seed ) { return seed.region_id == id; } );
        }
        else if( m_category == 2 )
        {
            m_structure.stiffeners.erase( m_structure.stiffeners.begin() + m_index );
        }
        else
        {
            m_structure.bends.erase( m_structure.bends.begin() + m_index );
        }

        m_changed = true;
        EndModal( wxID_OK );
    }

    BOARD_STRUCTURE&             m_structure;
    int                          m_category;
    size_t                       m_index;
    EDA_DRAW_FRAME*              m_drawFrame;
    bool                         m_changed = false;
    wxTextCtrl*                  m_name = nullptr;
    wxTextCtrl*                  m_material = nullptr;
    wxTextCtrl*                  m_adhesive = nullptr;
    wxTextCtrl*                  m_thicknessCtrl = nullptr;
    wxTextCtrl*                  m_adhesiveThicknessCtrl = nullptr;
    wxTextCtrl*                  m_angleCtrl = nullptr;
    wxTextCtrl*                  m_radiusCtrl = nullptr;
    wxTextCtrl*                  m_neutralCtrl = nullptr;
    wxSpinCtrl*                  m_sequence = nullptr;
    wxCheckBox*                  m_autoNeutral = nullptr;
    wxChoice*                    m_stack = nullptr;
    wxChoice*                    m_side = nullptr;
    wxChoice*                    m_region = nullptr;
    std::unique_ptr<UNIT_BINDER> m_thicknessBinder;
    std::unique_ptr<UNIT_BINDER> m_adhesiveThicknessBinder;
    std::unique_ptr<UNIT_BINDER> m_angleBinder;
    std::unique_ptr<UNIT_BINDER> m_radiusBinder;
    std::unique_ptr<UNIT_BINDER> m_neutralBinder;
    std::vector<std::string>     m_stackIds;
    std::vector<std::string>     m_regionIds;
};

} // namespace


bool EditStructureFeatureProperties( wxWindow* aParent, BOARD_STRUCTURE& aStructure, int aCategory,
                                     size_t aIndex )
{
    DIALOG_STRUCTURE_PROPERTIES dialog( aParent, aStructure, aCategory, aIndex );
    dialog.ShowModal();
    return dialog.Changed();
}
