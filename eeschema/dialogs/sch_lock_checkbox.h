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

#pragma once

#include <algorithm>
#include <deque>
#include <sch_item.h>
#include <wx/checkbox.h>
#include <wx/sizer.h>


/// Common lock control immediately above the dialog's standard button row.
class SCH_LOCK_CHECKBOX : public wxCheckBox
{
public:
    SCH_LOCK_CHECKBOX( wxWindow* aParent, const SCH_ITEM& aItem, bool aMixed = false ) :
            wxCheckBox( aParent, wxID_ANY, _( "Locked" ), wxDefaultPosition, wxDefaultSize,
                        aMixed ? wxCHK_3STATE : wxCHK_2STATE )
    {
        SetToolTip( _( "Prevent items from being moved and/or resized on the canvas" ) );

        if( aMixed )
            Set3StateValue( wxCHK_UNDETERMINED );
        else
            SetValue( aItem.IsLockedLocally() );

        wxSizer* sizer = aParent->GetSizer();
        sizer->Insert( sizer->GetItemCount() - 1, this, 0, wxLEFT | wxTOP | wxBOTTOM,
                       aParent->FromDIP( 10 ) );
    }

    template<typename T>
    SCH_LOCK_CHECKBOX( wxWindow* aParent, const std::deque<T*>& aItems ) :
            SCH_LOCK_CHECKBOX( aParent, *aItems.front(),
                               std::any_of( aItems.begin(), aItems.end(),
                                            [&]( const T* aItem )
                                            {
                                                return aItem->IsLockedLocally()
                                                       != aItems.front()->IsLockedLocally();
                                            } ) )
    {}

    void ApplyTo( SCH_ITEM& aItem ) const
    {
        if( Get3StateValue() != wxCHK_UNDETERMINED )
            aItem.SetLocked( Get3StateValue() == wxCHK_CHECKED );
    }
};
