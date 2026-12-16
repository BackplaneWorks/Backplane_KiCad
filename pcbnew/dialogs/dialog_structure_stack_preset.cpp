/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "dialog_structure_stack_preset.h"

#include <board.h>
#include <confirm.h>
#include <dialog_shim.h>
#include <layer_ids.h>
#include <pcb_edit_frame.h>
#include <widgets/unit_binder.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include <wx/button.h>
#include <wx/choice.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

namespace
{
struct COPPER_PRESET
{
    wxString                  label;
    std::vector<PCB_LAYER_ID> layers; // top-to-bottom order
};

class STACK_PRESET_DIALOG : public DIALOG_SHIM
{
public:
    STACK_PRESET_DIALOG( PCB_EDIT_FRAME* aParent, BOARD_STRUCTURE& aStaged,
                         BOARD_STRUCTURE_STACK_KIND aKind, bool aForceNew ) :
            DIALOG_SHIM( aParent, wxID_ANY, _( "Regional Structure Stack" ), wxDefaultPosition,
                         wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER,
                         wxS( "RigidFlexStackPreset" ) ),
            m_frame( aParent ),
            m_staged( aStaged ),
            m_kind( aKind )
    {
        const bool flex  = aKind == BOARD_STRUCTURE_STACK_KIND::FLEX;
        auto*      outer = new wxBoxSizer( wxVERTICAL );

        if( !aForceNew )
        {
            for( const auto& stack : aStaged.stacks )
                if( stack.kind == aKind )
                    m_matching.push_back( &stack );
        }

        if( !m_matching.empty() )
        {
            outer->Add( new wxStaticText( this, wxID_ANY,
                                          _( "Use an existing regional structure stack:" ) ),
                        0, wxEXPAND | wxALL, 10 );

            m_existing = new wxChoice( this, wxID_ANY );
            for( const auto* stack : m_matching )
            {
                m_existing->Append( wxString::FromUTF8( stack->name ),
                                    const_cast<BOARD_STRUCTURE_STACK*>( stack ) );
            }

            m_existing->SetSelection( 0 );
            outer->Add( m_existing, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10 );
        }
        else
        {
            outer->Add( new wxStaticText(
                                this, wxID_ANY,
                                flex ? _( "Create a flex regional sub-stack for this board." )
                                     : _( "Create a rigid regional sub-stack for this board." ) ),
                        0, wxEXPAND | wxALL, 10 );

            auto* form = new wxFlexGridSizer( 0, 3, 6, 10 );
            form->AddGrowableCol( 1 );

            form->Add( new wxStaticText( this, wxID_ANY, _( "Stack name:" ) ), 0,
                       wxALIGN_CENTER_VERTICAL );
            m_name = new wxTextCtrl( this, wxID_ANY,
                                     flex ? _( "Flex_2L" ) : _( "Rigid_FR4" ),
                                     wxDefaultPosition, wxSize( 200, -1 ) );
            form->Add( m_name, 1, wxEXPAND );
            form->AddSpacer( 0 );

            buildCopperPresets( flex );
            form->Add( new wxStaticText( this, wxID_ANY, _( "Copper layers:" ) ), 0,
                       wxALIGN_CENTER_VERTICAL );
            m_copper = new wxChoice( this, wxID_ANY );
            for( const auto& preset : m_copperPresets )
                m_copper->Append( preset.label );
            if( !m_copperPresets.empty() )
                m_copper->SetSelection( 0 );
            form->Add( m_copper, 1, wxEXPAND );
            form->AddSpacer( 0 );

            auto addDistance = [&]( const wxString& aLabel, int64_t aDefaultNm,
                                    std::unique_ptr<UNIT_BINDER>& aBinder,
                                    wxTextCtrl*& aCtrl )
            {
                auto* lbl  = new wxStaticText( this, wxID_ANY, aLabel );
                auto* txt  = new wxTextCtrl( this, wxID_ANY );
                auto* unit = new wxStaticText( this, wxID_ANY, wxS( "mm" ) );

                form->Add( lbl, 0, wxALIGN_CENTER_VERTICAL );
                form->Add( txt, 1, wxEXPAND );
                form->Add( unit, 0, wxALIGN_CENTER_VERTICAL );

                if( m_frame )
                {
                    aBinder = std::make_unique<UNIT_BINDER>( m_frame, lbl, txt, unit );
                    aBinder->SetValue( aDefaultNm );
                }
                else
                {
                    txt->SetValue( wxString::FromCDouble( aDefaultNm * 1e-6, 3 ) );
                }

                aCtrl = txt;
            };

            addDistance( flex ? _( "Flex dielectric:" ) : _( "Rigid dielectric:" ),
                         flex ? 50000 : 1530000, m_dielectricBinder, m_dielectricCtrl );
            addDistance( _( "Copper thickness:" ), flex ? 18000 : 35000, m_copperBinder,
                         m_copperCtrl );

            outer->Add( form, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10 );
            SetInitialFocus( m_name );
        }

        auto* buttons = new wxStdDialogButtonSizer;
        buttons->AddButton( new wxButton( this, wxID_OK ) );
        buttons->AddButton( new wxButton( this, wxID_CANCEL ) );
        buttons->Realize();
        outer->Add( buttons, 0, wxEXPAND | wxALL, 10 );

        SetSizerAndFit( outer );
        finishDialogSettings();
        CentreOnParent();
    }

    const std::string& OutputStackId() const { return m_outputStackId; }

    bool TransferDataFromWindow() override
    {
        if( m_existing )
        {
            const int sel = m_existing->GetSelection();
            if( sel == wxNOT_FOUND )
                return false;

            auto* selected =
                    static_cast<BOARD_STRUCTURE_STACK*>( m_existing->GetClientData( sel ) );
            if( !selected )
                return false;

            m_outputStackId = selected->id;
            return true;
        }

        const wxString name = m_name ? m_name->GetValue().Trim( true ).Trim( false ) : wxString();
        if( name.empty() )
        {
            DisplayErrorMessage( this, _( "Enter a name for the regional stack." ) );
            return false;
        }

        if( m_dielectricBinder
            && !m_dielectricBinder->Validate( 0.001, 10.0, EDA_UNITS::MM ) )
        {
            return false;
        }

        if( m_copperBinder && !m_copperBinder->Validate( 0.001, 1.0, EDA_UNITS::MM ) )
            return false;

        auto readNm = []( const std::unique_ptr<UNIT_BINDER>& aBinder, wxTextCtrl* aCtrl,
                          int64_t& aNmOut ) -> bool
        {
            if( aBinder )
            {
                if( aBinder->IsNull() )
                    return false;
                aNmOut = aBinder->GetValue();
                return aNmOut > 0;
            }

            double mmVal = 0.0;
            if( !aCtrl || !( aCtrl->GetValue().ToCDouble( &mmVal ) || aCtrl->GetValue().ToDouble( &mmVal ) )
                || !std::isfinite( mmVal ) || mmVal <= 0.0 )
            {
                return false;
            }

            aNmOut = static_cast<int64_t>( std::llround( mmVal * 1e6 ) );
            return aNmOut > 0;
        };

        int64_t dielectricNm = 0;
        int64_t copperNm     = 0;

        if( !readNm( m_dielectricBinder, m_dielectricCtrl, dielectricNm )
            || !readNm( m_copperBinder, m_copperCtrl, copperNm ) )
        {
            DisplayErrorMessage(
                    this, _( "Enter positive dielectric and copper thicknesses." ) );
            return false;
        }

        const int presetIdx = m_copper ? m_copper->GetSelection() : 0;
        const std::vector<PCB_LAYER_ID> copperTopToBottom =
                ( presetIdx >= 0 && presetIdx < static_cast<int>( m_copperPresets.size() ) )
                        ? m_copperPresets[presetIdx].layers
                        : std::vector<PCB_LAYER_ID>{ F_Cu, B_Cu };

        const bool            flex = m_kind == BOARD_STRUCTURE_STACK_KIND::FLEX;
        BOARD_STRUCTURE_STACK stack;
        stack.id = flex ? "flex-starter" : "rigid-starter";

        int suffix = 1;
        while( std::any_of( m_staged.stacks.begin(), m_staged.stacks.end(),
                            [&]( const auto& s ) { return s.id == stack.id; } ) )
        {
            stack.id = ( flex ? "flex-starter-" : "rigid-starter-" ) + std::to_string( suffix++ );
        }

        stack.name = name.ToUTF8().data();
        stack.kind = m_kind;

        // Build centered ply stack from bottom to top.
        const size_t nCu   = copperTopToBottom.size();
        const size_t nDiel = nCu > 1 ? nCu - 1 : 1;
        const int64_t perDielNm = std::max<int64_t>( 1000, dielectricNm / static_cast<int64_t>( nDiel ) );
        const int64_t totalNm   = static_cast<int64_t>( nCu ) * copperNm
                                  + static_cast<int64_t>( nDiel ) * perDielNm;

        int64_t z = -totalNm / 2;

        // copperTopToBottom is ordered top -> bottom; emit bottom -> top for increasing Z.
        for( size_t i = nCu; i-- > 0; )
        {
            const PCB_LAYER_ID cuLayer = copperTopToBottom[i];
            const std::string  cuId    = "cu-" + std::to_string( nCu - i );
            stack.materials.push_back( { cuId, "copper", "Copper", copperNm, copperNm, copperNm } );
            stack.layers.push_back( { cuId, static_cast<int>( cuLayer ), z } );
            z += copperNm;

            if( i > 0 )
            {
                const std::string dielId = ( flex ? "flex-core-" : "rigid-diel-" )
                                           + std::to_string( nCu - i );
                stack.materials.push_back( { dielId, "dielectric",
                                             flex ? "Polyimide" : "FR-4", perDielNm, perDielNm,
                                             perDielNm } );
                stack.layers.push_back( { dielId, -1, z } );
                z += perDielNm;
            }
        }

        for( PCB_LAYER_ID cuLayer : copperTopToBottom )
            stack.copper_layers.push_back( static_cast<int>( cuLayer ) );

        m_staged.stacks.push_back( std::move( stack ) );
        m_outputStackId = m_staged.stacks.back().id;
        return true;
    }

private:
    void buildCopperPresets( bool aFlex )
    {
        const BOARD*              board = m_frame ? m_frame->GetBoard() : nullptr;
        std::vector<PCB_LAYER_ID> enabledCu;

        if( board )
        {
            for( PCB_LAYER_ID layer : LSET( board->GetEnabledLayers() & LSET::AllCuMask() ).CuStack() )
                enabledCu.push_back( layer );
        }

        auto labelFor = [&]( const std::vector<PCB_LAYER_ID>& aLayers ) -> wxString
        {
            wxString out;
            for( PCB_LAYER_ID l : aLayers )
            {
                if( !out.empty() )
                    out += wxS( " / " );
                out += board ? board->GetLayerName( l ) : LayerName( l );
            }
            return out;
        };

        if( enabledCu.size() >= 4 )
        {
            const std::vector<PCB_LAYER_ID> innerPair = { enabledCu[1], enabledCu[2] };

            if( aFlex )
            {
                m_copperPresets.push_back( { labelFor( innerPair ) + _( " (inner flex core)" ),
                                             innerPair } );
                m_copperPresets.push_back( { labelFor( { F_Cu, B_Cu } ), { F_Cu, B_Cu } } );
            }
            else
            {
                m_copperPresets.push_back(
                        { wxString::Format( _( "All %zu copper layers (%s)" ), enabledCu.size(),
                                            labelFor( enabledCu ) ),
                          enabledCu } );
                m_copperPresets.push_back( { labelFor( { F_Cu, B_Cu } ), { F_Cu, B_Cu } } );
            }
        }
        else
        {
            m_copperPresets.push_back( { labelFor( { F_Cu, B_Cu } ), { F_Cu, B_Cu } } );
        }
    }

    PCB_EDIT_FRAME*                           m_frame;
    BOARD_STRUCTURE&                          m_staged;
    BOARD_STRUCTURE_STACK_KIND                m_kind;
    std::vector<const BOARD_STRUCTURE_STACK*> m_matching;
    std::vector<COPPER_PRESET>                m_copperPresets;
    wxChoice*                                 m_existing = nullptr;
    wxTextCtrl*                               m_name = nullptr;
    wxChoice*                                 m_copper = nullptr;
    wxTextCtrl*                               m_dielectricCtrl = nullptr;
    wxTextCtrl*                               m_copperCtrl = nullptr;
    std::unique_ptr<UNIT_BINDER>              m_dielectricBinder;
    std::unique_ptr<UNIT_BINDER>              m_copperBinder;
    std::string                               m_outputStackId;
};

} // namespace


bool ChooseStructureStack( PCB_EDIT_FRAME* aParent, BOARD_STRUCTURE& aStaged,
                           BOARD_STRUCTURE_STACK_KIND aKind, std::string& aOutputStackId,
                           bool aForceNew )
{
    BOARD_STRUCTURE     working = aStaged;
    STACK_PRESET_DIALOG dialog( aParent, working, aKind, aForceNew );

    if( dialog.ShowModal() != wxID_OK )
        return false;

    aOutputStackId = dialog.OutputStackId();
    aStaged        = std::move( working );
    return true;
}
