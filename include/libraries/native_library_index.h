// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <kicommon.h>
#include <wx/arrstr.h>
#include <atomic>
#include <map>
#include <string>
#include <vector>

/**
 * Scan native library names without retaining a DOM. Only accept the scan
 * when the native parser previously validated these exact bytes and produced
 * the same ordered names. A miss must always go through the native parser.
 */
class KICOMMON_API NATIVE_LIBRARY_INDEX
{
public:
    explicit NATIVE_LIBRARY_INDEX( const wxString& aPath );

    bool ScanSymbols( const std::atomic<bool>& aCancelled );
    bool ScanFootprints( std::map<wxString, std::string>& aFiles,
                         const std::atomic<bool>& aCancelled );
    bool Current( const wxString& aPath ) const;
    void Confirm( const wxArrayString& aParsed ) const;

    wxString              path;
    std::vector<wxString> names;

private:
    bool matches();
    std::string m_receipt;
    std::string m_digest;
    std::string m_stamp;
};
