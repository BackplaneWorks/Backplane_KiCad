/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright (C) 2020 Jon Evans <jon@craftyjon.com>
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>
#include <fstream>
#include <iomanip>
#include <utility>
#include <sstream>

#include <kiplatform/io.h>
#include <locale_io.h>
#include <pgm_base.h>
#include <gal/color4d.h>
#include <settings/json_settings.h>
#include <backplane_merge.h>
#include <backplane_coedit.h>
#include <settings/json_settings_internals.h>
#include <settings/nested_settings.h>
#include <settings/parameters.h>
#include <settings/bom_settings.h>
#include <settings/grid_settings.h>
#include <settings/aui_settings.h>
#include <wx/aui/framemanager.h>
#include <wx/config.h>
#include <wx/debug.h>
#include <wx/fileconf.h>
#include <wx/filename.h>
#include <wx/gdicmn.h>
#include <wx/log.h>
#include <wx/stdstream.h>
#include <wx/wfstream.h>


nlohmann::json::json_pointer JSON_SETTINGS_INTERNALS::PointerFromString( std::string aPath )
{
    std::replace( aPath.begin(), aPath.end(), '.', '/' );
    aPath.insert( 0, "/" );

    nlohmann::json::json_pointer p;

    try
    {
        p = nlohmann::json::json_pointer( aPath );
    }
    catch( ... )
    {
        wxASSERT_MSG( false, wxT( "Invalid pointer path in PointerFromString!" ) );
    }

    return p;
}


JSON_SETTINGS::JSON_SETTINGS( const wxString& aFilename, SETTINGS_LOC aLocation,
                              int aSchemaVersion, bool aCreateIfMissing, bool aCreateIfDefault,
                              bool aWriteFile ) :
        m_filename( aFilename ),
        m_legacy_filename( "" ),
        m_location( aLocation ),
        m_createIfMissing( aCreateIfMissing ),
        m_createIfDefault( aCreateIfDefault ),
        m_writeFile( aWriteFile ),
        m_modified( false ),
        m_fileSynced( false ),
        m_lastSaveFailed( false ),
        m_deleteLegacyAfterMigration( true ),
        m_writeImplicitly( true ),
        m_resetParamsIfMissing( true ),
        m_schemaVersion( aSchemaVersion ),
        m_isFutureFormat( false ),
        m_manager( nullptr )
{
    m_internals = std::make_unique<JSON_SETTINGS_INTERNALS>();

    try
    {
        m_internals->SetFromString( "meta.filename", GetFullFilename() );
    }
    catch( ... )
    {
        wxLogTrace( traceSettings, wxT( "Error: Could not create filename field for %s" ), GetFullFilename() );
    }


    m_params.emplace_back( new PARAM<int>( "meta.version", &m_schemaVersion, m_schemaVersion, true ) );
}


JSON_SETTINGS::~JSON_SETTINGS()
{
    // ReleaseNestedSettings erases from m_nested_settings, so snapshot first to avoid
    // iterating an invalidated container
    std::vector<NESTED_SETTINGS*> nestedToRelease( m_nested_settings );

    for( NESTED_SETTINGS* nested : nestedToRelease )
        ReleaseNestedSettings( nested );

    for( PARAM_BASE* param: m_params )
        delete param;

    m_params.clear();
}


wxString JSON_SETTINGS::GetFullFilename() const
{
    if( m_filename.AfterLast( '.' ) == getFileExt() )
        return m_filename;

    return wxString( m_filename + "." + getFileExt() );
}


nlohmann::json& JSON_SETTINGS::At( const std::string& aPath )
{
    return m_internals->At( aPath );
}


bool JSON_SETTINGS::Contains( const std::string& aPath ) const
{
    return m_internals->contains( JSON_SETTINGS_INTERNALS::PointerFromString( aPath ) );
}


JSON_SETTINGS_INTERNALS* JSON_SETTINGS::Internals()
{
    return m_internals.get();
}


void JSON_SETTINGS::Load()
{
    for( PARAM_BASE* param : m_params )
    {
        try
        {
            param->Load( *this, m_resetParamsIfMissing );
        }
        catch( ... )
        {
            // Skip unreadable parameters in file
            wxLogTrace( traceSettings, wxT( "param '%s' load err" ), param->GetJsonPath().c_str() );
        }
    }
}


bool JSON_SETTINGS::LoadFromFile( const wxString& aDirectory )
{
    // First, load all params to default values
    m_internals->clear();
    Load();

    bool success         = true;
    bool migrated        = false;
    bool legacy_migrated = false;

    LOCALE_IO locale;

    auto migrateFromLegacy =
            [&] ( wxFileName& aPath )
            {
                // Backup and restore during migration so that the original can be mutated if
                // convenient
                bool backed_up = false;
                wxFileName temp;

                if( aPath.IsDirWritable() )
                {
                    temp.AssignTempFileName( aPath.GetFullPath() );

                    if( !wxCopyFile( aPath.GetFullPath(), temp.GetFullPath() ) )
                    {
                        wxLogTrace( traceSettings, wxT( "%s: could not create temp file for migration" ),
                                    GetFullFilename() );
                    }
                    else
                    {
                        backed_up = true;
                    }
                }

                // Silence popups if legacy file is read-only
                wxLogNull doNotLog;

                wxConfigBase::DontCreateOnDemand();
                auto cfg = std::make_unique<wxFileConfig>( wxT( "" ), wxT( "" ), aPath.GetFullPath() );

                // If migrate fails or is not implemented, fall back to built-in defaults that
                // were already loaded above
                if( !MigrateFromLegacy( cfg.get() ) )
                {
                    success = false;
                    wxLogTrace( traceSettings, wxT( "%s: migrated; not all settings were found in legacy file" ),
                                GetFullFilename() );
                }
                else
                {
                    success = true;
                    wxLogTrace( traceSettings, wxT( "%s: migrated from legacy format" ), GetFullFilename() );
                }

                if( backed_up )
                {
                    cfg.reset();

                    if( !wxCopyFile( temp.GetFullPath(), aPath.GetFullPath() ) )
                    {
                        wxLogTrace( traceSettings, wxT( "migrate; copy temp file %s to %s failed" ),
                                    temp.GetFullPath(), aPath.GetFullPath() );
                    }

                    if( !wxRemoveFile( temp.GetFullPath() ) )
                    {
                        wxLogTrace( traceSettings, wxT( "migrate; failed to remove temp file %s" ),
                                    temp.GetFullPath() );
                    }
                 }

                // Either way, we want to clean up the old file afterwards
                legacy_migrated = true;
            };

    wxFileName path;

    if( aDirectory.empty() )
    {
        path.Assign( m_filename );
        path.SetExt( getFileExt() );
    }
    else
    {
        path.Assign( aDirectory, m_filename, getFileExt() );
    }

    if( !path.Exists() )
    {
        // Case 1: legacy migration, no .json extension yet
        path.SetExt( getLegacyFileExt() );

        if( path.Exists() )
        {
            migrateFromLegacy( path );
        }
        // Case 2: legacy filename is different from new one
        else if( !m_legacy_filename.empty() )
        {
            path.SetName( m_legacy_filename );

            if( path.Exists() )
                migrateFromLegacy( path );
        }
        else
        {
            success = false;
        }
    }
    else
    {
        if( !path.IsFileWritable() )
            m_writeFile = false;

        bool parseError = false;
        bool parsed = parseAndMigrate(
                [&]( nlohmann::json& aDoc )
                {
                    wxFFileInputStream fp( path.GetFullPath(), wxT( "rt" ) );
                    wxStdInputStream   fstream( fp );

                    if( !fp.IsOk() )
                    {
                        wxLogTrace( traceSettings, wxT( "%s exists but can't be opened for read" ),
                                    GetFullFilename() );
                        return false;
                    }

                    aDoc = nlohmann::json::parse( fstream, nullptr, ALLOW_EXCEPTIONS, IGNORE_COMMENTS );
                    return true;
                },
                migrated, parseError );

        if( !parsed )
            success = false;

        if( parseError )
        {
            wxLogTrace( traceSettings, wxT( "Attempting migration in case file is in legacy format" ) );
            migrateFromLegacy( path );
        }
    }

    // Co-editing: what the file holds, as the base of later merges (the file as written, not the
    // migrated copy, so our own file never reads as another writer's change).
    if( mergesWithDisk() && success )
    {
        std::optional<nlohmann::json> disk = readDiskJson( path.GetFullPath() );
        m_diskBase = std::make_unique<nlohmann::json>(
                disk ? *disk : *static_cast<nlohmann::json*>( m_internals.get() ) );
    }

    // Backplane embedding (#1185): an embedded frame starts with the geometry it saved, not the stock one.
    if( KeepWindowGeometry() )
        UnstashWindowGeometry( *static_cast<nlohmann::json*>( m_internals.get() ) );

    // Now that we have new data in the JSON structure, load the params again
    Load();

    // And finally load any nested settings
    for( NESTED_SETTINGS* settings : m_nested_settings )
        settings->LoadFromFile();

    wxLogTrace( traceSettings, wxT( "Loaded <%s> with schema %d" ), GetFullFilename(), m_schemaVersion );

    // Settle migration and default fill in the store so that only a later change is a modification
    if( !m_writeImplicitly )
        Store();

    m_modified = false;

    // A missing backing file leaves the store empty, which must not count as synchronized
    m_fileSynced = success;

    // Skip writeback when running QA tests
    bool doWrite = m_writeFile && m_writeImplicitly && !wxGetEnv( wxT( "KICAD_INHIBIT_SETTINGS_WRITES" ), nullptr );

    // If we migrated, clean up the legacy file (with no extension). Save the migrated
    // contents FIRST so that if the save fails we still have the legacy file on disk to
    // fall back to -- otherwise a crash mid-migration leaves the user with neither copy.
    if( doWrite && ( legacy_migrated || migrated ) )
    {
        if( m_deleteLegacyAfterMigration )
        {
            bool savedMigrated = SaveToFile( aDirectory, true );

            if( savedMigrated && legacy_migrated && !wxRemoveFile( path.GetFullPath() ) )
            {
                wxLogTrace( traceSettings, wxT( "Warning: could not remove legacy file %s" ), path.GetFullPath() );
            }
            else if( !savedMigrated )
            {
                wxLogTrace( traceSettings, wxT( "Migrated save of %s failed; leaving legacy file intact" ),
                            GetFullFilename() );
            }
        }
    }

    return success;
}


bool JSON_SETTINGS::parseAndMigrate( const std::function<bool( nlohmann::json& )>& aParse, bool& aMigrated,
                                     bool& aParseError )
{
    bool success = true;

    try
    {
        nlohmann::json& doc = *static_cast<nlohmann::json*>( m_internals.get() );

        if( !aParse( doc ) )
            return true;

        // Save whatever we loaded, before doing any migration etc
        m_internals->m_original = doc;

        // If parse succeeds, check if schema migration is required
        int filever = -1;

        try
        {
            filever = m_internals->Get<int>( "meta.version" );
        }
        catch( ... )
        {
            wxLogTrace( traceSettings, wxT( "%s: file version could not be read!" ), GetFullFilename() );
            success = false;
        }

        if( filever >= 0 && filever < m_schemaVersion )
        {
            wxLogTrace( traceSettings, wxT( "%s: attempting migration from version %d to %d" ), GetFullFilename(),
                        filever, m_schemaVersion );

            if( Migrate() )
            {
                aMigrated = true;

                // A save must not bring back keys the migration renamed or removed
                m_internals->m_original = doc;
            }
            else
            {
                wxLogTrace( traceSettings, wxT( "%s: migration failed!" ), GetFullFilename() );
            }
        }
        else if( filever > m_schemaVersion )
        {
            wxLogTrace( traceSettings, wxT( "%s: warning: file version %d is newer than latest (%d)" ),
                        GetFullFilename(), filever, m_schemaVersion );
            m_isFutureFormat = true;
        }
    }
    catch( nlohmann::json::parse_error& error )
    {
        success = false;
        aParseError = true;

        // The message text can carry a token of the document, which may be a password
        wxLogTrace( traceSettings, wxT( "Json parse error reading %s (id %d, byte %d)" ), GetFullFilename(),
                    error.id, static_cast<int>( error.byte ) );
    }

    return success;
}


bool JSON_SETTINGS::LoadFromBuffer( const std::string& aContents )
{
    m_internals->clear();
    Load();

    // No LOCALE_IO here, this runs on library load threads and a wxLocale would race the GUI thread
    bool migrated = false;
    bool parseError = false;

    bool success = parseAndMigrate(
            [&]( nlohmann::json& aDoc )
            {
                aDoc = nlohmann::json::parse( aContents, nullptr, ALLOW_EXCEPTIONS, IGNORE_COMMENTS );
                return true;
            },
            migrated, parseError );

    Load();

    m_modified = false;
    m_fileSynced = success;

    return success;
}


bool JSON_SETTINGS::Store()
{
    for( PARAM_BASE* param : m_params )
    {
        try
        {
            m_modified |= !param->MatchesFile( *this );
            param->Store( this );
        }
        catch( const std::exception& e )
        {
            wxLogTrace( traceSettings, wxT( "param '%s' store err: %s" ), param->GetJsonPath().c_str(), e.what() );
        }
    }

    return m_modified;
}


void JSON_SETTINGS::ResetToDefaults()
{
    for( PARAM_BASE* param : m_params )
        param->SetDefault();
}


std::map<std::string, nlohmann::json> JSON_SETTINGS::GetFileHistories()
{
    std::map<std::string, nlohmann::json> histories;

    for( const std::string& candidate : { std::string( "system.file_history" ) } )
    {
        if( Contains( candidate ) )
            histories[candidate] = GetJson( candidate ).value();
    }

    return histories;
}


bool JSON_SETTINGS::SaveToFile( const wxString& aDirectory, bool aForce )
{
    m_lastSaveFailed = false;

    if( !m_writeFile )
        return false;

    // A non-GUI CLI process (kicad-cli) never edits user preferences or GUI view state, so it
    // must not create or rewrite files in the person's user settings folder (from OnPgmExit,
    // BIN_MOD::End/FlushAndRelease, or schema migration during LoadFromFile).
    if( GetLocation() == SETTINGS_LOC::USER && PgmOrNull() && !PgmOrNull()->IsGUI() )
        return false;

    // Default PROJECT won't have a filename set
    if( m_filename.IsEmpty() )
        return false;

    wxFileName path;

    if( aDirectory.empty() )
    {
        path.Assign( m_filename );
        path.SetExt( getFileExt() );
    }
    else
    {
        wxString dir( aDirectory );
        path.Assign( dir, m_filename, getFileExt() );
    }

    if( !m_createIfMissing && !path.FileExists() )
    {
        wxLogTrace( traceSettings,
                    wxT( "File for %s doesn't exist and m_createIfMissing == false; not saving" ),
                    GetFullFilename() );
        return false;
    }

    bool modified = flushToStore();

    // Backplane embedding (#1185): the stock window geometry stays as the person's file has it.
    if( KeepWindowGeometry() )
    {
        std::optional<nlohmann::json> disk;

        if( path.FileExists() )
            disk = readDiskJson( path.GetFullPath() );

        // An unreadable file leaves the stock geometry out rather than writing the embedded frame's.
        StashWindowGeometry( *static_cast<nlohmann::json*>( m_internals.get() ), disk ? &*disk : nullptr );
    }

    m_lastSyncMerged = false;

    // Co-editing: another writer changed the file since we read it.  Merge instead of
    // overwriting their changes with our stale copy.
    if( mergesWithDisk() && m_diskBase && path.FileExists() )
    {
        if( std::optional<nlohmann::json> disk = readDiskJson( path.GetFullPath() );
            disk && *disk != *m_diskBase )
        {
            mergeDisk( *disk );
            modified = true;
        }
    }

    if( !modified && !aForce && path.FileExists() )
    {
        wxLogTrace( traceSettings, wxT( "%s contents not modified, skipping save" ), GetFullFilename() );
        return false;
    }
    else if( !modified && !aForce && !m_createIfDefault )
    {
        wxLogTrace( traceSettings, wxT( "%s contents still default and m_createIfDefault == false; not saving" ),
                    GetFullFilename() );
        return false;
    }

    wxLogTrace( traceSettings, wxT( "Saving %s" ), GetFullFilename() );

    bool success = true;

    try
    {
        std::string  payload = formatFileContents();
        wxString     writeError;

        // Last-chance skip for the case where the dirty heuristic fired but the serialized payload
        // still equals the on-disk bytes (e.g. key reordering or normalization). Avoids bumping the
        // project file timestamps for a no-op rewrite; see #24402. A genuine change yields a
        // differing payload and is always written.
        if( !aForce && path.FileExists() )
        {
            std::ifstream existing( path.GetFullPath().fn_str(), std::ios::in | std::ios::binary );

            if( existing )
            {
                std::string current( ( std::istreambuf_iterator<char>( existing ) ),
                                     std::istreambuf_iterator<char>() );

                // Only trust an equal comparison from a clean read; on any read error fall through
                // and write, preferring data safety over avoiding a rewrite.
                if( !existing.bad() && current == payload )
                {
                    wxLogTrace( traceSettings, wxT( "%s on-disk contents match payload, skipping write" ),
                                GetFullFilename() );

                    m_modified = false;

                    return false;
                }
            }
        }

        // The destination is only checked once there is something to write, so that a store with
        // no changes is skipped rather than reported as a failure to save
        if( !path.DirExists() && !path.Mkdir() )
        {
            wxLogTrace( traceSettings, wxT( "Warning: could not create path %s, can't save %s" ),
                        path.GetPath(), GetFullFilename() );
            success = false;
        }
        else if(   ( path.FileExists() && !path.IsFileWritable() )
                || ( !path.FileExists() && !path.IsDirWritable() ) )
        {
            wxLogTrace( traceSettings, wxT( "File for %s is read-only; not saving" ), GetFullFilename() );
            success = false;
        }
        else if( !KIPLATFORM::IO::AtomicWriteFile( path.GetFullPath(), payload.data(), payload.size(),
                                                   &writeError ) )
        {
            wxLogTrace( traceSettings, wxT( "Warning: could not save %s: %s" ), GetFullFilename(), writeError );
            success = false;
        }
    }
    catch( nlohmann::json::exception& error )
    {
        wxLogTrace( traceSettings, wxT( "Catch error: could not save %s. Json error %s" ), GetFullFilename(),
                    error.what() );
        success = false;
    }
    catch( ... )
    {
        wxLogTrace( traceSettings, wxT( "Error: could not save %s." ) );
        success = false;
    }

    if( success )
    {
        m_modified = false;
        m_fileSynced = true;

        // The base is what we just wrote, as it reads back: our own save is never a change by
        // another writer (a merge and a settings refresh after every save).
        if( mergesWithDisk() )
        {
            std::optional<nlohmann::json> disk = readDiskJson( path.GetFullPath() );
            m_diskBase = std::make_unique<nlohmann::json>(
                    disk ? *disk : *static_cast<nlohmann::json*>( m_internals.get() ) );
        }
    }

    m_lastSaveFailed = !success;

    return success;
}


namespace
{
bool s_keepWindowGeometry = false;

// Embedded geometry's own sub-object, beside the stock keys of a window object and of "aui".
const char* const EMBED_KEY = "embed";

// No screen layout puts a window or a panel edge this far out (embedded frames park at -30000).
constexpr double GEOMETRY_LIMIT = 20000;

bool endsWith( const std::string& aText, const char* aSuffix )
{
    const size_t n = std::char_traits<char>::length( aSuffix );
    return aText.size() >= n && aText.compare( aText.size() - n, n, aSuffix ) == 0;
}

bool isAuiSizeKey( const std::string& aKey )
{
    return endsWith( aKey, "_width" ) || endsWith( aKey, "_height" ) || endsWith( aKey, "_size" )
           || endsWith( aKey, "_pos" ) || endsWith( aKey, "_proportion" );
}

const char* const WINDOW_GEOMETRY_KEYS[] = { "pos_x",   "pos_y",       "size_x",   "size_y",
                                             "maximized", "display", "perspective", "aui_state" };

bool isWindow( const nlohmann::json& aObj )
{
    return aObj.is_object() && aObj.contains( "size_x" ) && aObj.contains( "size_y" );
}

// A value an embedded frame may keep: no position or size out of range.  An aui_state's dock
// "proportion" is a weight (often 100000) and "index"/"version"/"layer"/"row" are counts, so only
// pixel members count there.
bool sane( const nlohmann::json& aValue, const std::string& aKey = std::string() )
{
    if( aValue.is_number() )
    {
        if( aKey == "proportion" || aKey == "index" || aKey == "version" )
            return true;

        return std::abs( aValue.get<double>() ) < GEOMETRY_LIMIT;
    }

    // wx 3.2's perspective string: "...;bestw=1239146100;prop=100000|dock_size(4,0,0)=788723092|"
    if( aValue.is_string() && aKey == "perspective" )
    {
        const std::string text = aValue.get<std::string>();

        for( size_t eq = text.find( '=' ); eq != std::string::npos; eq = text.find( '=', eq + 1 ) )
        {
            size_t      sep = text.find_last_of( ";|", eq );
            size_t      nameStart = sep == std::string::npos ? 0 : sep + 1;
            std::string name = text.substr( nameStart, eq - nameStart );
            size_t      end = text.find_first_of( ";|", eq );
            std::string number = text.substr( eq + 1, end == std::string::npos ? std::string::npos : end - eq - 1 );

            // a pane's pixel items and dock sizes; "state" is a bit field and "prop" a weight
            static const std::set<std::string> sizes = { "bestw", "besth", "minw",   "minh",   "maxw",
                                                         "maxh",  "floatx", "floaty", "floatw", "floath" };

            if( ( !sizes.count( name ) && name.rfind( "dock_size(", 0 ) != 0 ) || number.empty() || number.find_first_not_of( "-0123456789" ) != std::string::npos
                || number.find_first_of( "0123456789" ) == std::string::npos )
                continue;

            if( number.size() > 9 || std::abs( std::stod( number ) ) >= GEOMETRY_LIMIT )
                return false;
        }

        return true;
    }

    if( aValue.is_object() )
    {
        for( auto it = aValue.begin(); it != aValue.end(); ++it )
        {
            if( !sane( it.value(), it.key() ) )
                return false;
        }
    }
    else if( aValue.is_array() )
    {
        for( const nlohmann::json& item : aValue )
        {
            if( !sane( item, aKey ) )
                return false;
        }
    }

    return true;
}

const nlohmann::json* member( const nlohmann::json* aObj, const std::string& aKey )
{
    if( aObj && aObj->is_object() && aObj->contains( aKey ) )
        return &( *aObj )[aKey];

    return nullptr;
}

// Save: aStore's value of each key goes to aStore.embed (when sane); the stock key gets aDisk's
// value back, or is removed when aDisk lacks it.
void stash( nlohmann::json& aStore, const nlohmann::json* aDisk, const std::vector<std::string>& aKeys )
{
    nlohmann::json embed = nlohmann::json::object();

    // The file's embed object is the newer one (another embedded session may have saved since).
    if( const nlohmann::json* diskEmbed = member( aDisk, EMBED_KEY ); diskEmbed && diskEmbed->is_object() )
        embed = *diskEmbed;
    else if( aStore.contains( EMBED_KEY ) && aStore[EMBED_KEY].is_object() )
        embed = aStore[EMBED_KEY];

    for( const std::string& key : aKeys )
    {
        if( aStore.contains( key ) && sane( aStore[key], key ) )
            embed[key] = aStore[key];

        if( const nlohmann::json* diskValue = member( aDisk, key ) )
            aStore[key] = *diskValue;
        else
            aStore.erase( key );
    }

    if( embed.empty() )
        aStore.erase( EMBED_KEY );
    else
        aStore[EMBED_KEY] = embed;
}

// Load: the stock keys take the embed object's (sane) values.
void unstash( nlohmann::json& aStore )
{
    if( !aStore.contains( EMBED_KEY ) || !aStore[EMBED_KEY].is_object() )
        return;

    const nlohmann::json embed = aStore[EMBED_KEY];

    for( auto it = embed.begin(); it != embed.end(); ++it )
    {
        if( sane( it.value(), it.key() ) )
            aStore[it.key()] = it.value();
    }
}

std::vector<std::string> windowKeys( const nlohmann::json& aStore, const nlohmann::json* aDisk )
{
    std::vector<std::string> keys;

    for( const char* key : WINDOW_GEOMETRY_KEYS )
    {
        if( aStore.contains( key ) || member( aDisk, key ) )
            keys.emplace_back( key );
    }

    return keys;
}

std::vector<std::string> auiKeys( const nlohmann::json& aStore, const nlohmann::json* aDisk )
{
    std::vector<std::string> keys;

    for( const nlohmann::json* obj : { &aStore, aDisk } )
    {
        if( !obj || !obj->is_object() )
            continue;

        for( auto it = obj->begin(); it != obj->end(); ++it )
        {
            if( isAuiSizeKey( it.key() ) && std::find( keys.begin(), keys.end(), it.key() ) == keys.end() )
                keys.push_back( it.key() );
        }
    }

    return keys;
}

// What a geometry object is: a window's, the top-level "aui" panel sizes, or a library chooser's
// (design_block_chooser is also the design-blocks panel docked in the frame).
enum class GEOMETRY_KIND { WINDOW, AUI, CHOOSER };

using GEOMETRY_FUNC = std::function<void( nlohmann::json&, const nlohmann::json*, GEOMETRY_KIND )>;

const char* const CHOOSER_SIZE_KEYS[] = { "width", "height", "sash_h", "sash_v", "sash_pos_h", "sash_pos_v" };

std::vector<std::string> chooserKeys( const nlohmann::json& aStore, const nlohmann::json* aDisk )
{
    std::vector<std::string> keys;

    for( const char* key : CHOOSER_SIZE_KEYS )
    {
        if( aStore.contains( key ) || member( aDisk, key ) )
            keys.emplace_back( key );
    }

    return keys;
}

// Every window object under aStore (and "aui" at the top), with aDisk's object at the same path.
void forEachGeometry( nlohmann::json& aStore, const nlohmann::json* aDisk, bool aTop, const GEOMETRY_FUNC& aFunc )
{
    if( !aStore.is_object() )
        return;

    if( isWindow( aStore ) )
        aFunc( aStore, aDisk, GEOMETRY_KIND::WINDOW );

    for( auto it = aStore.begin(); it != aStore.end(); ++it )
    {
        if( it.key() == EMBED_KEY || !it.value().is_object() )
            continue;

        if( aTop && it.key() == "aui" )
            aFunc( it.value(), member( aDisk, "aui" ), GEOMETRY_KIND::AUI );
        else if( aTop && endsWith( it.key(), "_chooser" ) )
            aFunc( it.value(), member( aDisk, it.key() ), GEOMETRY_KIND::CHOOSER );
        else
            forEachGeometry( it.value(), member( aDisk, it.key() ), false, aFunc );
    }
}
} // namespace


void JSON_SETTINGS::SetKeepWindowGeometry( bool aKeep )
{
    s_keepWindowGeometry = aKeep;
}


bool JSON_SETTINGS::KeepWindowGeometry()
{
    return s_keepWindowGeometry;
}


void JSON_SETTINGS::StashWindowGeometry( nlohmann::json& aStore, const nlohmann::json* aDisk )
{
    forEachGeometry( aStore, aDisk, true,
                     []( nlohmann::json& aObj, const nlohmann::json* aDiskObj, GEOMETRY_KIND aKind )
                     {
                         switch( aKind )
                         {
                         case GEOMETRY_KIND::WINDOW:  stash( aObj, aDiskObj, windowKeys( aObj, aDiskObj ) ); break;
                         case GEOMETRY_KIND::AUI:     stash( aObj, aDiskObj, auiKeys( aObj, aDiskObj ) ); break;
                         case GEOMETRY_KIND::CHOOSER: stash( aObj, aDiskObj, chooserKeys( aObj, aDiskObj ) ); break;
                         }
                     } );
}


void JSON_SETTINGS::UnstashWindowGeometry( nlohmann::json& aStore )
{
    forEachGeometry( aStore, nullptr, true,
                     []( nlohmann::json& aObj, const nlohmann::json*, GEOMETRY_KIND ) { unstash( aObj ); } );
}


bool JSON_SETTINGS::flushToStore()
{
    bool modified = false;

    for( NESTED_SETTINGS* settings : m_nested_settings )
    {
        wxCHECK2( settings, continue );

        modified |= settings->SaveToFile();
    }

    modified |= Store();

    return modified;
}


const nlohmann::json& JSON_SETTINGS::originalJson() const
{
    return m_internals->m_original;
}


void JSON_SETTINGS::eraseKey( const std::string& aPath )
{
    const nlohmann::json::json_pointer key = JSON_SETTINGS_INTERNALS::PointerFromString( aPath );

    // A save merges memory over the file as loaded, so the key has to leave both
    for( nlohmann::json* json : { static_cast<nlohmann::json*>( m_internals.get() ), &m_internals->m_original } )
    {
        if( json->contains( key ) )
            json->at( key.parent_pointer() ).erase( key.back() );
    }
}


std::string JSON_SETTINGS::formatFileContents()
{
    LOCALE_IO dummy;

    nlohmann::json toSave = m_internals->m_original;

    for( PARAM_BASE* param : m_params )
    {
        if( param->ClearUnknownKeys() )
        {
            nlohmann::json_pointer p = JSON_SETTINGS_INTERNALS::PointerFromString( param->GetJsonPath() );

            toSave[p] = nlohmann::json::object();
        }
    }

    toSave.update( m_internals->begin(), m_internals->end(), /* merge_objects = */ true );

    return toSave.dump( 2 ) + '\n';
}


const std::string JSON_SETTINGS::FormatAsString()
{
    Store();

    LOCALE_IO dummy;

    std::stringstream buffer;
    buffer << std::setw( 2 ) << *m_internals << std::endl;

    return buffer.str();
}


bool JSON_SETTINGS::LoadFromRawFile( const wxString& aPath )
{
    try
    {
        wxFFileInputStream fp( aPath, wxT( "rt" ) );
        wxStdInputStream   fstream( fp );

        if( fp.IsOk() )
        {
            *static_cast<nlohmann::json*>( m_internals.get() ) = nlohmann::json::parse( fstream, nullptr,
                                                                                        ALLOW_EXCEPTIONS,
                                                                                        IGNORE_COMMENTS );
        }
        else
        {
            return false;
        }
    }
    catch( nlohmann::json::parse_error& error )
    {
        wxLogTrace( traceSettings, wxT( "Json parse error reading %s (id %d, byte %d)" ), aPath, error.id,
                    static_cast<int>( error.byte ) );

        return false;
    }

    // Now that we have new data in the JSON structure, load the params again
    Load();
    return true;
}


std::optional<nlohmann::json> JSON_SETTINGS::GetJson( const std::string& aPath ) const
{
    nlohmann::json::json_pointer ptr = m_internals->PointerFromString( aPath );

    if( m_internals->contains( ptr ) )
    {
        try
        {
            return std::optional<nlohmann::json>{ m_internals->at( ptr ) };
        }
        catch( ... )
        {
        }
    }

    return std::optional<nlohmann::json>{};
}


template<typename ValueType>
std::optional<ValueType> JSON_SETTINGS::Get( const std::string& aPath ) const
{
    if( std::optional<nlohmann::json> ret = GetJson( aPath ) )
    {
        try
        {
            return ret->get<ValueType>();
        }
        catch( ... )
        {
        }
    }

    return std::nullopt;
}


// Instantiate all required templates here to allow reducing scope of json.hpp
template KICOMMON_API std::optional<bool>
                      JSON_SETTINGS::Get<bool>( const std::string& aPath ) const;
template KICOMMON_API std::optional<double>
                      JSON_SETTINGS::Get<double>( const std::string& aPath ) const;
template KICOMMON_API std::optional<float>
                      JSON_SETTINGS::Get<float>( const std::string& aPath ) const;
template KICOMMON_API std::optional<int> JSON_SETTINGS::Get<int>( const std::string& aPath ) const;
template KICOMMON_API std::optional<unsigned int>
                      JSON_SETTINGS::Get<unsigned int>( const std::string& aPath ) const;
template KICOMMON_API std::optional<unsigned long long>
                      JSON_SETTINGS::Get<unsigned long long>( const std::string& aPath ) const;
template KICOMMON_API std::optional<std::string>
                      JSON_SETTINGS::Get<std::string>( const std::string& aPath ) const;
template KICOMMON_API std::optional<nlohmann::json>
                      JSON_SETTINGS::Get<nlohmann::json>( const std::string& aPath ) const;
template KICOMMON_API std::optional<KIGFX::COLOR4D>
                      JSON_SETTINGS::Get<KIGFX::COLOR4D>( const std::string& aPath ) const;
template KICOMMON_API std::optional<BOM_FIELD>
                      JSON_SETTINGS::Get<BOM_FIELD>( const std::string& aPath ) const;
template KICOMMON_API std::optional<BOM_PRESET>
                      JSON_SETTINGS::Get<BOM_PRESET>( const std::string& aPath ) const;
template KICOMMON_API std::optional<BOM_FMT_PRESET>
                      JSON_SETTINGS::Get<BOM_FMT_PRESET>( const std::string& aPath ) const;
template KICOMMON_API std::optional<GRID>
                      JSON_SETTINGS::Get<GRID>( const std::string& aPath ) const;
template KICOMMON_API std::optional<wxPoint>
                      JSON_SETTINGS::Get<wxPoint>( const std::string& aPath ) const;
template KICOMMON_API std::optional<wxSize>
                      JSON_SETTINGS::Get<wxSize>( const std::string& aPath ) const;
template KICOMMON_API std::optional<wxRect>
                      JSON_SETTINGS::Get<wxRect>( const std::string& aPath ) const;
template KICOMMON_API std::optional<wxAuiPaneInfo>
                      JSON_SETTINGS::Get<wxAuiPaneInfo>( const std::string& aPath ) const;
template KICOMMON_API std::optional<KIGFX::CROSS_HAIR_MODE>
                      JSON_SETTINGS::Get<KIGFX::CROSS_HAIR_MODE>( const std::string& aPath ) const;

template<typename ValueType>
void JSON_SETTINGS::Set( const std::string& aPath, ValueType aVal )
{
    m_internals->SetFromString( aPath, std::move( aVal ) );
}


// Instantiate all required templates here to allow reducing scope of json.hpp
template KICOMMON_API void JSON_SETTINGS::Set<bool>( const std::string& aPath, bool aValue );
template KICOMMON_API void JSON_SETTINGS::Set<double>( const std::string& aPath, double aValue );
template KICOMMON_API void JSON_SETTINGS::Set<float>( const std::string& aPath, float aValue );
template KICOMMON_API void JSON_SETTINGS::Set<int>( const std::string& aPath, int aValue );
template KICOMMON_API void JSON_SETTINGS::Set<unsigned int>( const std::string& aPath,
                                                             unsigned int       aValue );
template KICOMMON_API void JSON_SETTINGS::Set<unsigned long long>( const std::string& aPath,
                                                                   unsigned long long aValue );
template KICOMMON_API void JSON_SETTINGS::Set<const char*>( const std::string& aPath,
                                                            const char*        aValue );
template KICOMMON_API void JSON_SETTINGS::Set<std::string>( const std::string& aPath,
                                                            std::string        aValue );
template KICOMMON_API void JSON_SETTINGS::Set<nlohmann::json>( const std::string& aPath,
                                                               nlohmann::json     aValue );
template KICOMMON_API void JSON_SETTINGS::Set<KIGFX::COLOR4D>( const std::string& aPath,
                                                               KIGFX::COLOR4D     aValue );
template KICOMMON_API void JSON_SETTINGS::Set<BOM_FIELD>( const std::string& aPath,
                                                          BOM_FIELD          aValue );
template KICOMMON_API void JSON_SETTINGS::Set<BOM_PRESET>( const std::string& aPath,
                                                           BOM_PRESET         aValue );
template KICOMMON_API void JSON_SETTINGS::Set<BOM_FMT_PRESET>( const std::string& aPath,
                                                               BOM_FMT_PRESET     aValue );
template KICOMMON_API void JSON_SETTINGS::Set<GRID>( const std::string& aPath, GRID aValue );
template KICOMMON_API void JSON_SETTINGS::Set<wxPoint>( const std::string& aPath, wxPoint aValue );
template KICOMMON_API void JSON_SETTINGS::Set<wxSize>( const std::string& aPath, wxSize aValue );
template KICOMMON_API void JSON_SETTINGS::Set<wxRect>( const std::string& aPath, wxRect aValue );
template KICOMMON_API void JSON_SETTINGS::Set<wxAuiPaneInfo>( const std::string& aPath,
                                                              wxAuiPaneInfo      aValue );
template KICOMMON_API void JSON_SETTINGS::Set<KIGFX::CROSS_HAIR_MODE>( const std::string& aPath,
                                                                        KIGFX::CROSS_HAIR_MODE aValue );


void JSON_SETTINGS::registerMigration( int aOldSchemaVersion, int aNewSchemaVersion,
                                       std::function<bool()> aMigrator )
{
    wxASSERT( aNewSchemaVersion > aOldSchemaVersion );
    wxASSERT( aNewSchemaVersion <= m_schemaVersion );
    m_migrators[aOldSchemaVersion] = std::make_pair( aNewSchemaVersion, aMigrator );
}


bool JSON_SETTINGS::Migrate()
{
    int filever = m_internals->Get<int>( "meta.version" );

    while( filever < m_schemaVersion )
    {
        wxASSERT( m_migrators.count( filever ) > 0 );

        if( !m_migrators.count( filever ) )
        {
            wxLogTrace( traceSettings, wxT( "Migrator missing for %s version %d!" ), typeid( *this ).name(),
                        filever );
            return false;
        }

        std::pair<int, std::function<bool()>> pair = m_migrators.at( filever );

        if( pair.second() )
        {
            wxLogTrace( traceSettings, wxT( "Migrated %s from %d to %d" ), typeid( *this ).name(), filever,
                        pair.first );
            filever = pair.first;
            m_internals->At( "meta.version" ) = filever;
        }
        else
        {
            wxLogTrace( traceSettings, wxT( "Migration failed for %s from %d to %d" ), typeid( *this ).name(),
                        filever, pair.first );
            return false;
        }
    }

    return true;
}


bool JSON_SETTINGS::MigrateFromLegacy( wxConfigBase* aLegacyConfig )
{
    wxLogTrace( traceSettings, wxT( "MigrateFromLegacy() not implemented for %s" ), typeid( *this ).name() );
    return false;
}


bool JSON_SETTINGS::SetIfPresent( const nlohmann::json& aObj, const std::string& aPath, wxString& aTarget )
{
    nlohmann::json::json_pointer ptr = JSON_SETTINGS_INTERNALS::PointerFromString( aPath );

    if( aObj.contains( ptr ) && aObj.at( ptr ).is_string() )
    {
        aTarget = aObj.at( ptr ).get<wxString>();
        return true;
    }

    return false;
}


bool JSON_SETTINGS::SetIfPresent( const nlohmann::json& aObj, const std::string& aPath, bool& aTarget )
{
    nlohmann::json::json_pointer ptr = JSON_SETTINGS_INTERNALS::PointerFromString( aPath );

    if( aObj.contains( ptr ) && aObj.at( ptr ).is_boolean() )
    {
        aTarget = aObj.at( ptr ).get<bool>();
        return true;
    }

    return false;
}


bool JSON_SETTINGS::SetIfPresent( const nlohmann::json& aObj, const std::string& aPath, int& aTarget )
{
    nlohmann::json::json_pointer ptr = JSON_SETTINGS_INTERNALS::PointerFromString( aPath );

    if( aObj.contains( ptr ) && aObj.at( ptr ).is_number_integer() )
    {
        aTarget = aObj.at( ptr ).get<int>();
        return true;
    }

    return false;
}


bool JSON_SETTINGS::SetIfPresent( const nlohmann::json& aObj, const std::string& aPath, unsigned int& aTarget )
{
    nlohmann::json::json_pointer ptr = JSON_SETTINGS_INTERNALS::PointerFromString( aPath );

    if( aObj.contains( ptr ) && aObj.at( ptr ).is_number_unsigned() )
    {
        aTarget = aObj.at( ptr ).get<unsigned int>();
        return true;
    }

    return false;
}


template<typename ValueType>
bool JSON_SETTINGS::fromLegacy( wxConfigBase* aConfig, const std::string& aKey, const std::string& aDest )
{
    ValueType val;

    if( aConfig->Read( aKey, &val ) )
    {
        try
        {
            ( *m_internals )[aDest] = val;
        }
        catch( ... )
        {
            wxASSERT_MSG( false, wxT( "Could not write value in fromLegacy!" ) );
            return false;
        }

        return true;
    }

    return false;
}


// Explicitly declare these because we only support a few types anyway, and it means we can keep
// wxConfig detail out of the header file
template
KICOMMON_API bool JSON_SETTINGS::fromLegacy<int>( wxConfigBase*, const std::string&, const std::string& );

template
KICOMMON_API bool JSON_SETTINGS::fromLegacy<double>( wxConfigBase*, const std::string&, const std::string& );

template
KICOMMON_API bool JSON_SETTINGS::fromLegacy<bool>( wxConfigBase*, const std::string&, const std::string& );


bool JSON_SETTINGS::fromLegacyString( wxConfigBase* aConfig, const std::string& aKey, const std::string& aDest )
{
    wxString str;

    if( aConfig->Read( aKey, &str ) )
    {
        try
        {
            ( *m_internals )[aDest] = str.ToUTF8();
        }
        catch( ... )
        {
            wxASSERT_MSG( false, wxT( "Could not write value in fromLegacyString!" ) );
            return false;
        }

        return true;
    }

    return false;
}


bool JSON_SETTINGS::fromLegacyColor( wxConfigBase* aConfig, const std::string& aKey, const std::string& aDest )
{
    wxString str;

    if( aConfig->Read( aKey, &str ) )
    {
        KIGFX::COLOR4D color;
        color.SetFromWxString( str );

        try
        {
            nlohmann::json js = nlohmann::json::array( { color.r, color.g, color.b, color.a } );
            ( *m_internals )[aDest] = std::move( js );
        }
        catch( ... )
        {
            wxASSERT_MSG( false, wxT( "Could not write value in fromLegacyColor!" ) );
            return false;
        }

        return true;
    }

    return false;
}


void JSON_SETTINGS::AddNestedSettings( NESTED_SETTINGS* aSettings )
{
    wxLogTrace( traceSettings, wxT( "AddNestedSettings %s" ), aSettings->GetFilename() );
    m_nested_settings.push_back( aSettings );
}


void JSON_SETTINGS::ReleaseNestedSettings( NESTED_SETTINGS* aSettings )
{
    if( !aSettings || !m_manager )
        return;

    auto it = std::find_if( m_nested_settings.begin(), m_nested_settings.end(),
                            [&aSettings]( const JSON_SETTINGS* aPtr )
                            {
                                return aPtr == aSettings;
                            } );

    if( it != m_nested_settings.end() )
    {
        wxLogTrace( traceSettings, wxT( "Flush and release %s" ), ( *it )->GetFilename() );

        // Flush the nested state into the parent and propagate genuine dirtiness so a later parent
        // save persists it; the nested object is gone by then, so this is the parent's only signal.
        // Default-fill of params absent from an older file no longer reports modified, so releasing
        // an unchanged nested setting on editor close does not falsely dirty the parent (#24402).
        m_modified |= ( *it )->SaveToFile();
        m_nested_settings.erase( it );
    }

    aSettings->SetParent( nullptr );
}


// Specializations to allow conversion between wxString and std::string via JSON_SETTINGS API
template<>
std::optional<wxString> JSON_SETTINGS::Get( const std::string& aPath ) const
{
    if( std::optional<nlohmann::json> opt_json = GetJson( aPath ) )
        return wxString( opt_json->get<std::string>().c_str(), wxConvUTF8 );

    return std::nullopt;
}


template<>
void JSON_SETTINGS::Set<wxString>( const std::string& aPath, wxString aVal )
{
    ( *m_internals )[aPath] = aVal.ToUTF8();
}


template<typename ResultType>
ResultType JSON_SETTINGS::fetchOrDefault( const nlohmann::json& aJson, const std::string& aKey,
                                          ResultType aDefault )
{
    ResultType ret = std::move( aDefault );

    try
    {
        if( aJson.contains( aKey ) )
            ret = aJson.at( aKey ).get<ResultType>();
    }
    catch( ... )
    {
    }

    return ret;
}


template
KICOMMON_API std::string JSON_SETTINGS::fetchOrDefault( const nlohmann::json& aJson, const std::string& aKey,
                                                        std::string aDefault );


template
KICOMMON_API bool JSON_SETTINGS::fetchOrDefault( const nlohmann::json& aJson, const std::string& aKey, bool aDefault );


std::optional<nlohmann::json> JSON_SETTINGS::readDiskJson( const wxString& aPath ) const
{
    try
    {
        std::ifstream in( aPath.fn_str(), std::ios::in | std::ios::binary );

        if( !in )
            return std::nullopt;

        return nlohmann::json::parse( in, nullptr, true, true );
    }
    catch( ... )
    {
        return std::nullopt;
    }
}


void JSON_SETTINGS::mergeDisk( const nlohmann::json& aDisk )
{
    nlohmann::json& ours = *static_cast<nlohmann::json*>( m_internals.get() );

    std::vector<BACKPLANE_MERGE::CONFLICT> conflicts;
    nlohmann::json merged = BACKPLANE_MERGE::MergeJson( *m_diskBase, ours, aDisk, conflicts );

    m_lastMergeConflicts.clear();

    for( const BACKPLANE_MERGE::CONFLICT& c : conflicts )
    {
        m_lastMergeConflicts.emplace_back( c.path,
                                           nlohmann::json( { { "base", c.base },
                                                             { "ours", c.ours },
                                                             { "theirs", c.theirs } } ).dump() );
    }

    bool changed = merged != ours;
    ours = merged;
    m_diskBase = std::make_unique<nlohmann::json>( aDisk );

    // Nothing of ours changed (the file differed only where we agree): no reload of the settings.
    m_lastSyncMerged = changed;

    if( !changed )
        return;

    // Bring the merged values into the parameters, and the nested settings (board setup, net
    // classes) from their part of the document.
    Load();

    for( NESTED_SETTINGS* settings : m_nested_settings )
        settings->LoadFromFile();

    if( !conflicts.empty() )
    {
        COEDIT::NOTICE notice;
        notice.kind = "settings_conflict";
        notice.doc = "project";
        nlohmann::json list = nlohmann::json::array();

        for( const BACKPLANE_MERGE::CONFLICT& c : conflicts )
            list.push_back( { { "path", c.path }, { "kept", c.ours }, { "file", c.theirs } } );

        notice.json = list.dump();
        COEDIT::PostNotice( notice );
    }
}


bool JSON_SETTINGS::MergeFromDisk( const wxString& aDirectory )
{
    m_lastSyncMerged = false;

    if( !mergesWithDisk() || !m_diskBase || m_filename.IsEmpty() )
        return false;

    wxFileName path;

    if( aDirectory.empty() )
    {
        path.Assign( m_filename );
        path.SetExt( getFileExt() );
    }
    else
    {
        path.Assign( aDirectory, m_filename, getFileExt() );
    }

    std::optional<nlohmann::json> disk = readDiskJson( path.GetFullPath() );

    if( !disk || *disk == *m_diskBase )
        return false;

    flushToStore();
    mergeDisk( *disk );

    // Unsaved when the merge kept something the file does not have.
    m_modified = *static_cast<nlohmann::json*>( m_internals.get() ) != *disk;
    return true;
}
